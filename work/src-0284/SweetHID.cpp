/*
 * SWEET: HID event services for the iOS userland (backboardd's HID event
 * system).
 *
 * backboardd watches for IOService objects with HIDServiceSupport = true,
 * opens them with IOServiceOpen type 'esuc' (IOHIDEventServiceUserClient,
 * compiled here from IOHIDFamily-1915.140.3, the version the iOS 16.7
 * userland ships) and reads serialized IOHIDEvents from the user client's
 * shared queue. This file has the minimal IOHIDEventService base class and
 * two services:
 *
 *   SweetHIDButtons  consumer-control keys (power, volume, home)
 *   SweetHIDTouch    the built-in touch screen (digitizer collections)
 *
 * Hardware drivers feed them through the C entry points sweet_hid_key()
 * and sweet_hid_touch(). Boot-arg sweethidtest=N (seconds) presses Home
 * every N seconds, to test the event path without input hardware.
 */
#include <IOKit/IOLib.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOService.h>
#include <IOKit/IOTimerEventSource.h>
#include <libkern/c++/OSArray.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSString.h>
#include <pexpert/pexpert.h>
#include <pexpert/device_tree.h>
#include <kern/clock.h>

/*
 * Presented (logical) display size: ADT /arm-io/disp0 canvas-width/height
 * (tools/mkadt.py; 1125x2436 = iPhone X @3x, 750x1624 = the same 375x812
 * points @2x, 2.25x fewer pixels for CoreAnimation's CPU renderer).
 * AppleCLCD and SweetHIDTouch must agree on it.
 */
static void
sweet_canvas_size(int *w, int *h)
{
	DTEntry e;
	void const *p;
	unsigned int sz;
	if (SecureDTLookupEntry(NULL, "/arm-io/disp0", &e) != kSuccess) {
		return;
	}
	if (SecureDTGetProperty(e, "canvas-width", &p, &sz) == kSuccess && sz == 4 && *(const uint32_t *)p) {
		*w = (int)*(const uint32_t *)p;
	}
	if (SecureDTGetProperty(e, "canvas-height", &p, &sz) == kSuccess && sz == 4 && *(const uint32_t *)p) {
		*h = (int)*(const uint32_t *)p;
	}
}

#include "IOHIDEventService.h"
#include "IOHIDEventServiceUserClient.h"
#include "IOHIDEvent.h"
#include "IOHIDKeys.h"
#include "IOHIDPrivateKeys.h"
#include "IOHIDUsageTables.h"

extern "C" uint64_t mach_absolute_time(void);
extern "C" void sweet_stage_mark(unsigned int bit);
extern "C" void sweet_fb_power_key_toggle(void);

/* One open client: the user client and its event callback. */
class IOHIDEventServiceClient : public OSObject {
	OSDeclareDefaultStructors(IOHIDEventServiceClient);
public:
	bool                       initClient() { return OSObject::init(); }
	IOService                 *client;
	void                      *context;
	IOHIDEventService::Action  action;
};
OSDefineMetaClassAndStructors(IOHIDEventServiceClient, OSObject);

#define super IOService
OSDefineMetaClassAndStructors(IOHIDEventService, IOService);

bool
IOHIDEventService::start(IOService *provider)
{
	if (!super::start(provider)) {
		return false;
	}
	_clientLock = IOLockAlloc();
	_clients = OSArray::withCapacity(2);
	_hidWorkLoop = getWorkLoop();
	if (!_clientLock || !_clients || !_hidWorkLoop) {
		return false;
	}
	_hidWorkLoop->retain();
	_hidGate = IOCommandGate::commandGate(this);
	if (!_hidGate || _hidWorkLoop->addEventSource(_hidGate) != kIOReturnSuccess) {
		return false;
	}

	OSString *transport = getTransport();
	OSString *product = getProduct();
	setProperty(kIOHIDTransportKey, transport);
	setProperty(kIOHIDProductKey, product);
	setProperty(kIOHIDManufacturerKey, "Sweet");
	setProperty(kIOHIDVendorIDKey, getVendorID(), 32);
	setProperty(kIOHIDProductIDKey, getProductID(), 32);
	setProperty(kIOHIDLocationIDKey, (unsigned long long)getProductID(), 32);
	setProperty(kIOHIDReportIntervalKey, getReportInterval(), 32);
	setProperty(kIOHIDPrimaryUsagePageKey, getPrimaryUsagePage(), 32);
	setProperty(kIOHIDPrimaryUsageKey, getPrimaryUsage(), 32);
	setProperty(kIOHIDBuiltInKey, kOSBooleanTrue);
	OSSafeReleaseNULL(transport);
	OSSafeReleaseNULL(product);

	OSDictionary *pair = OSDictionary::withCapacity(2);
	OSArray *pairs = OSArray::withCapacity(1);
	OSNumber *page = OSNumber::withNumber(getPrimaryUsagePage(), 32);
	OSNumber *usage = OSNumber::withNumber(getPrimaryUsage(), 32);
	if (pair && pairs && page && usage) {
		pair->setObject(kIOHIDDeviceUsagePageKey, page);
		pair->setObject(kIOHIDDeviceUsageKey, usage);
		pairs->setObject(pair);
		setProperty(kIOHIDDeviceUsagePairsKey, pairs);
	}
	OSSafeReleaseNULL(pair);
	OSSafeReleaseNULL(pairs);
	OSSafeReleaseNULL(page);
	OSSafeReleaseNULL(usage);

	/* What IOHIDFamily's "IOHIDEventServiceUserClient" personality merges in. */
	setProperty("HIDServiceSupport", kOSBooleanTrue);
	setProperty("IOUserClientClass", "IOHIDEventServiceUserClient");
	return true;
}

void
IOHIDEventService::free(void)
{
	if (_hidGate && _hidWorkLoop) {
		_hidWorkLoop->removeEventSource(_hidGate);
	}
	OSSafeReleaseNULL(_hidGate);
	OSSafeReleaseNULL(_hidWorkLoop);
	OSSafeReleaseNULL(_clients);
	if (_clientLock) {
		IOLockFree(_clientLock);
		_clientLock = NULL;
	}
	super::free();
}

bool
IOHIDEventService::open(IOService *client, IOOptionBits options, void *context, Action action)
{
	IOHIDEventServiceClient *data = OSTypeAlloc(IOHIDEventServiceClient);
	bool ok = false;

	if (data && data->initClient()) {
		data->client = client;
		data->context = context;
		data->action = action;
		ok = super::open(client, options, data);
	}
	OSSafeReleaseNULL(data);
	IOLog("SWEET HID: %s open by %s -> %d\n", getName(), client ? client->getName() : "?", ok);
	if (ok) {
		sweet_stage_mark(1u << 5);      /* HID service opened by backboardd/IOHIDEventServiceUserClient */
	}
	return ok;
}

void
IOHIDEventService::close(IOService *forClient, IOOptionBits options)
{
	super::close(forClient, options);
}

bool
IOHIDEventService::handleOpen(IOService *client, IOOptionBits options __unused, void *argument)
{
	IOHIDEventServiceClient *data = OSDynamicCast(IOHIDEventServiceClient, (OSObject *)argument);
	bool ok = false;

	if (!data) {
		return false;
	}
	IOLockLock(_clientLock);
	if (!handleIsOpenLocked(client)) {
		/* Copy on write: dispatchEvent iterates a snapshot without the lock. */
		OSArray *next = OSArray::withArray(_clients, _clients->getCount() + 1);
		if (next && next->setObject(data)) {
			_clients->release();
			_clients = next;
			ok = true;
		} else {
			OSSafeReleaseNULL(next);
		}
	}
	IOLockUnlock(_clientLock);
	return ok;
}

void
IOHIDEventService::handleClose(IOService *client, IOOptionBits options __unused)
{
	IOLockLock(_clientLock);
	OSArray *next = OSArray::withCapacity(_clients->getCount());
	if (next) {
		for (unsigned int i = 0; i < _clients->getCount(); i++) {
			IOHIDEventServiceClient *data = (IOHIDEventServiceClient *)_clients->getObject(i);
			if (data->client != client) {
				next->setObject(data);
			}
		}
		_clients->release();
		_clients = next;
	}
	IOLockUnlock(_clientLock);
}

bool
IOHIDEventService::handleIsOpenLocked(const IOService *client) const
{
	for (unsigned int i = 0; i < _clients->getCount(); i++) {
		IOHIDEventServiceClient *data = (IOHIDEventServiceClient *)_clients->getObject(i);
		if (client == NULL || data->client == client) {
			return true;
		}
	}
	return false;
}

bool
IOHIDEventService::handleIsOpen(const IOService *client) const
{
	IOLockLock(_clientLock);
	bool open = handleIsOpenLocked(client);
	IOLockUnlock(_clientLock);
	return open;
}

void
IOHIDEventService::dispatchEvent(IOHIDEvent *event, IOOptionBits options)
{
	OSArray *clients;

	event->setSenderID(getRegistryEntryID());
	IOLockLock(_clientLock);
	clients = _clients;
	clients->retain();
	IOLockUnlock(_clientLock);

	for (unsigned int i = 0; i < clients->getCount(); i++) {
		IOHIDEventServiceClient *data = (IOHIDEventServiceClient *)clients->getObject(i);
		if (data->action) {
			(*data->action)(data->client, this, data->context, event, options);
		}
	}
	clients->release();
}

IOHIDEvent *
IOHIDEventService::copyEvent(IOHIDEventType type __unused, IOHIDEvent *matching __unused, IOOptionBits options __unused)
{
	return NULL;
}

IOHIDEvent *
IOHIDEventService::copyMatchingEvent(OSDictionary *matching __unused)
{
	return NULL;
}

IOReturn
IOHIDEventService::setElementValue(UInt32 usagePage __unused, UInt32 usage __unused, UInt32 value __unused)
{
	return kIOReturnUnsupported;
}

IOReturn
IOHIDEventService::setProperties(OSObject *properties)
{
	/* The event system pushes its settings here; nothing to configure. */
	return OSDynamicCast(OSDictionary, properties) ? kIOReturnSuccess : kIOReturnBadArgument;
}

UInt32
IOHIDEventService::getPrimaryUsagePage()
{
	return 0;
}

UInt32
IOHIDEventService::getPrimaryUsage()
{
	return 0;
}

OSString *
IOHIDEventService::getTransport()
{
	return OSString::withCString("SPU");
}

OSString *
IOHIDEventService::getProduct()
{
	return OSString::withCString(getName());
}

UInt32
IOHIDEventService::getVendorID()
{
	return 0x05ac;
}

UInt32
IOHIDEventService::getProductID()
{
	return 0;
}

UInt32
IOHIDEventService::getReportInterval()
{
	return 10000;	/* us */
}

IOReturn
IOHIDEventService::newUserClient(task_t owningTask, void *securityID, UInt32 type,
    OSDictionary *properties, IOUserClient **handler)
{
	IOUserClient *client;

	if (type != kIOHIDEventServiceUserClientType) {
		IOLog("SWEET HID: %s user client type 0x%x unsupported\n", getName(), (unsigned)type);
		return super::newUserClient(owningTask, securityID, type, properties, handler);
	}
	client = OSTypeAlloc(IOHIDEventServiceUserClient);
	if (!client) {
		return kIOReturnNoMemory;
	}
	if (!client->initWithTask(owningTask, securityID, type)) {
		client->release();
		IOLog("SWEET HID: %s user client init refused\n", getName());
		return kIOReturnBadArgument;
	}
	if (!client->attach(this)) {
		client->release();
		return kIOReturnUnsupported;
	}
	if (!client->start(this)) {
		client->detach(this);
		client->release();
		return kIOReturnUnsupported;
	}
	*handler = client;
	return kIOReturnSuccess;
}

/*
 * 0280: IOHIDDevice -> IOHIDInterface -> IOHIDEventDriver.
 *
 * The kernel tree does not carry Apple's IOHIDFamily kext, so this is a
 * self-contained implementation of the pieces backboardd expects: an
 * IOHIDDevice subclass that publishes HIDDefaultBehavior + descriptor and
 * parses reports, an IOHIDInterface child, and an IOHIDEventDriver event
 * service that parses the descriptor's keyboard/consumer elements from the
 * report 2 bits and dispatches standard IOHIDEvent keyboard events.
 */
static void
sweet_set_string_prop(IOService *service, const char *key, OSString *value)
{
	if (value) {
		service->setProperty(key, value);
		value->release();
	}
}

static void
sweet_set_number_prop(IOService *service, const char *key, OSNumber *value)
{
	if (value) {
		service->setProperty(key, value);
		value->release();
	}
}

static void
sweet_copy_prop(IOService *dst, IOService *src, const char *key)
{
	OSObject *obj = src ? src->copyProperty(key) : NULL;
	if (obj) {
		dst->setProperty(key, obj);
		obj->release();
	}
}

class IOHIDElement : public OSObject {
	OSDeclareDefaultStructors(IOHIDElement);
public:
	bool initWithValues(UInt32 usagePage, UInt32 usage, UInt32 reportID,
	    UInt32 startBit, UInt32 reportSize, UInt32 reportCount,
	    SInt32 logicalMin, SInt32 logicalMax, UInt32 type,
	    UInt32 collectionType, UInt32 flags);
	UInt32 getUsagePage() const { return fUsagePage; }
	UInt32 getUsage() const { return fUsage; }
	UInt32 getReportID() const { return fReportID; }
	UInt32 getStartBit() const { return fStartBit; }
	UInt32 getType() const { return fType; }
	UInt32 getCollectionType() const { return fCollectionType; }
	UInt32 getValue() const { return fValue; }
	UInt32 getPreviousValue() const { return fPreviousValue; }
	AbsoluteTime getTimeStamp() const { return fTimestamp; }
	bool processReport(UInt8 reportID, const UInt8 *data, UInt32 reportBits,
	    AbsoluteTime timeStamp, bool *changed);
private:
	UInt32 fUsagePage;
	UInt32 fUsage;
	UInt32 fReportID;
	UInt32 fStartBit;
	UInt32 fReportSize;
	UInt32 fReportCount;
	SInt32 fLogicalMin;
	SInt32 fLogicalMax;
	UInt32 fType;
	UInt32 fCollectionType;
	UInt32 fFlags;
	UInt32 fValue;
	UInt32 fPreviousValue;
	AbsoluteTime fTimestamp;
};

class IOHIDInterface;
class IOHIDEventDriver;

class IOHIDDevice : public IOService {
	OSDeclareDefaultStructors(IOHIDDevice);
public:
	virtual bool start(IOService *provider) APPLE_KEXT_OVERRIDE;
	virtual void free(void) APPLE_KEXT_OVERRIDE;
	virtual bool handleStart(IOService *provider);
	virtual bool newReportDescriptor(OSData **descriptor);
	virtual OSString *newTransportString() const;
	virtual OSString *newManufacturerString() const;
	virtual OSString *newProductString() const;
	virtual OSNumber *newVendorIDNumber() const;
	virtual OSNumber *newProductIDNumber() const;
	virtual OSNumber *newVersionNumber() const;
	virtual OSNumber *newLocationIDNumber() const;
	virtual OSNumber *newReportIntervalNumber() const;
	virtual OSNumber *newPrimaryUsagePageNumber() const;
	virtual OSNumber *newPrimaryUsageNumber() const;
	virtual IOReturn handleReport(IOMemoryDescriptor *report, IOHIDReportType reportType,
	    IOOptionBits options);
	virtual IOReturn handleReportWithTime(AbsoluteTime timeStamp, IOMemoryDescriptor *report,
	    IOHIDReportType reportType, IOOptionBits options);
	OSArray *getElements() const { return fElements; }
	OSArray *getUsagePairs() const { return fUsagePairs; }
	UInt32 getPrimaryUsagePage() const { return fPrimaryUsagePage; }
	UInt32 getPrimaryUsage() const { return fPrimaryUsage; }
	UInt32 getReportCount() const { return fReportCount; }
	UInt32 getMaxInputReportSize() const { return fMaxInputReportSize; }
protected:
	bool parseReportDescriptor(const UInt8 *desc, UInt32 length);
	bool addUsagePair(UInt32 usagePage, UInt32 usage);
	bool createInterface();
	void publishDeviceProperties();
	OSArray *fElements;
	OSArray *fUsagePairs;
	IOHIDInterface *fInterface;
	IOLock *fLock;
	UInt32 fPrimaryUsagePage;
	UInt32 fPrimaryUsage;
	UInt32 fReportCount;
	UInt32 fMaxInputReportSize;
	bool fReadyForInputReports;
};

class IOHIDInterface : public IOService {
	OSDeclareDefaultStructors(IOHIDInterface);
public:
	bool initWithDevice(IOHIDDevice *owner, OSArray *elements);
	virtual bool start(IOService *provider) APPLE_KEXT_OVERRIDE;
	virtual void free(void) APPLE_KEXT_OVERRIDE;
	OSArray *createMatchingElements() { return fElements; }
	bool open(IOHIDEventDriver *client);
	void handleInterruptReport(AbsoluteTime timeStamp, IOMemoryDescriptor *report,
	    IOHIDReportType reportType, UInt32 reportID);
	IOHIDDevice *getOwner() const { return fOwner; }
protected:
	bool createEventDriver();
	IOHIDDevice *fOwner;
	IOHIDEventDriver *fDriver;
	OSArray *fElements;
};

class IOHIDEventDriver : public IOHIDEventService {
	OSDeclareDefaultStructors(IOHIDEventDriver);
public:
	virtual bool start(IOService *provider) APPLE_KEXT_OVERRIDE;
	virtual void free(void) APPLE_KEXT_OVERRIDE;
	void handleInterruptReport(AbsoluteTime timeStamp, IOMemoryDescriptor *report,
	    IOHIDReportType reportType, UInt32 reportID);
	void dispatchKeyboardEvent(AbsoluteTime timeStamp, UInt32 usagePage, UInt32 usage,
	    UInt32 value, UInt8 pressCount, Boolean longPress, UInt8 clickSpeed,
	    IOOptionBits options);
protected:
	virtual UInt32 getPrimaryUsagePage() APPLE_KEXT_OVERRIDE;
	virtual UInt32 getPrimaryUsage() APPLE_KEXT_OVERRIDE;
	virtual OSString *getTransport() APPLE_KEXT_OVERRIDE;
	virtual OSString *getProduct() APPLE_KEXT_OVERRIDE;
	virtual UInt32 getVendorID() APPLE_KEXT_OVERRIDE;
	virtual UInt32 getProductID() APPLE_KEXT_OVERRIDE;
	virtual UInt32 getReportInterval() APPLE_KEXT_OVERRIDE;
	bool parseElements(OSArray *elements);
	IOHIDInterface *fInterface;
	OSArray *fKeyboardElements;
	UInt32 fSupportedModifiers;
	bool fKeyboardDevice;
	bool fEscKeySupported;
	bool fReadyForInputReports;
};

OSDefineMetaClassAndStructors(IOHIDElement, OSObject);
OSDefineMetaClassAndStructors(IOHIDDevice, IOService);
OSDefineMetaClassAndStructors(IOHIDInterface, IOService);
OSDefineMetaClassAndStructors(IOHIDEventDriver, IOHIDEventService);

bool
IOHIDElement::initWithValues(UInt32 usagePage, UInt32 usage, UInt32 reportID,
    UInt32 startBit, UInt32 reportSize, UInt32 reportCount, SInt32 logicalMin,
    SInt32 logicalMax, UInt32 type, UInt32 collectionType, UInt32 flags)
{
	if (!OSObject::init()) {
		return false;
	}
	fUsagePage = usagePage;
	fUsage = usage;
	fReportID = reportID;
	fStartBit = startBit;
	fReportSize = reportSize;
	fReportCount = reportCount;
	fLogicalMin = logicalMin;
	fLogicalMax = logicalMax;
	fType = type;
	fCollectionType = collectionType;
	fFlags = flags;
	fValue = 0;
	fPreviousValue = 0;
	fTimestamp = 0;
	return true;
}

bool
IOHIDElement::processReport(UInt8 reportID, const UInt8 *data, UInt32 reportBits,
    AbsoluteTime timeStamp, bool *changed)
{
	if (!data || fReportID != reportID || !fReportSize || !fReportCount) {
		return false;
	}
	UInt64 totalBits = (UInt64)fReportSize * fReportCount;
	if (totalBits > 32 || (UInt64)fStartBit + totalBits > reportBits) {
		return false;
	}
	UInt32 readBits = (UInt32)totalBits;
	UInt32 value = 0;
	for (UInt32 i = 0; i < readBits; i++) {
		UInt32 bitIndex = fStartBit + i;
		UInt32 byteIndex = bitIndex >> 3;
		UInt32 bit = (data[byteIndex] >> (bitIndex & 7)) & 1;
		value |= (bit << i);
	}
	if (readBits < 32) {
		UInt32 mask = (1u << readBits) - 1u;
		value &= mask;
		if (fLogicalMin < 0 && (value & (1u << (readBits - 1)))) {
			value |= ~mask;
		}
	}
	fPreviousValue = fValue;
	bool didChange = (value != fPreviousValue);
	fValue = value;
	if (didChange) {
		fTimestamp = timeStamp;
	}
	if (changed) {
		*changed = didChange;
	}
	return didChange;
}

static UInt32
sweet_item_u32(const UInt8 *p, UInt32 n)
{
	UInt32 v = 0;
	for (UInt32 i = 0; i < n && i < 4; i++) {
		v |= (UInt32)p[i] << (8 * i);
	}
	return v;
}

static SInt32
sweet_item_s32(const UInt8 *p, UInt32 n)
{
	UInt32 v = sweet_item_u32(p, n);
	if (n == 1) {
		return (SInt32)(SInt8)(v & 0xff);
	}
	if (n == 2) {
		return (SInt32)(SInt16)(v & 0xffff);
	}
	return (SInt32)v;
}

bool
IOHIDDevice::handleStart(IOService *provider)
{
	(void)provider;
	return true;
}

bool
IOHIDDevice::newReportDescriptor(OSData **descriptor)
{
	if (descriptor) {
		*descriptor = NULL;
	}
	return false;
}

OSString *
IOHIDDevice::newTransportString() const
{
	return OSString::withCString("SPU");
}

OSString *
IOHIDDevice::newManufacturerString() const
{
	return OSString::withCString("Sweet");
}

OSString *
IOHIDDevice::newProductString() const
{
	return OSString::withCString("Sweet HID Device");
}

OSNumber *
IOHIDDevice::newVendorIDNumber() const
{
	return OSNumber::withNumber((UInt32)0x05ac, 32);
}

OSNumber *
IOHIDDevice::newProductIDNumber() const
{
	return OSNumber::withNumber((UInt32)1, 32);
}

OSNumber *
IOHIDDevice::newVersionNumber() const
{
	return OSNumber::withNumber((UInt32)1, 32);
}

OSNumber *
IOHIDDevice::newLocationIDNumber() const
{
	return OSNumber::withNumber((UInt32)1, 32);
}

OSNumber *
IOHIDDevice::newReportIntervalNumber() const
{
	return OSNumber::withNumber((UInt32)8000, 32);
}

OSNumber *
IOHIDDevice::newPrimaryUsagePageNumber() const
{
	return OSNumber::withNumber(fPrimaryUsagePage, 32);
}

OSNumber *
IOHIDDevice::newPrimaryUsageNumber() const
{
	return OSNumber::withNumber(fPrimaryUsage, 32);
}

bool
IOHIDDevice::addUsagePair(UInt32 usagePage, UInt32 usage)
{
	if (!fUsagePairs) {
		fUsagePairs = OSArray::withCapacity(2);
		if (!fUsagePairs) {
			return false;
		}
	}
	for (unsigned int i = 0; i < fUsagePairs->getCount(); i++) {
		OSDictionary *pair = OSDynamicCast(OSDictionary, fUsagePairs->getObject(i));
		OSNumber *page = pair ? OSDynamicCast(OSNumber, pair->getObject(kIOHIDDeviceUsagePageKey)) : NULL;
		OSNumber *use = pair ? OSDynamicCast(OSNumber, pair->getObject(kIOHIDDeviceUsageKey)) : NULL;
		if (page && use && page->unsigned32BitValue() == usagePage &&
		    use->unsigned32BitValue() == usage) {
			return true;
		}
	}
	OSDictionary *pair = OSDictionary::withCapacity(2);
	OSNumber *page = OSNumber::withNumber(usagePage, 32);
	OSNumber *use = OSNumber::withNumber(usage, 32);
	bool ok = (pair && page && use);
	if (ok) {
		pair->setObject(kIOHIDDeviceUsagePageKey, page);
		pair->setObject(kIOHIDDeviceUsageKey, use);
		fUsagePairs->setObject(pair);
	}
	OSSafeReleaseNULL(pair);
	OSSafeReleaseNULL(page);
	OSSafeReleaseNULL(use);
	return ok;
}

bool
IOHIDDevice::parseReportDescriptor(const UInt8 *desc, UInt32 length)
{
	enum { kMaxReportIDs = 32, kMaxUsages = 32 };
	struct CollectionFrame {
		UInt32 page;
		UInt32 usage;
		UInt32 type;
	};
	UInt32 usagePage = 0;
	SInt32 logicalMin = 0;
	SInt32 logicalMax = 0;
	UInt32 reportSize = 0;
	UInt32 reportCount = 0;
	UInt32 reportID = 0;
	UInt32 usageList[kMaxUsages];
	UInt32 usageCount = 0;
	UInt32 usageMin = 0;
	UInt32 usageMax = 0;
	bool hasUsageMin = false;
	bool hasUsageMax = false;
	UInt32 bitCursor[kMaxReportIDs];
	UInt32 maxBits[kMaxReportIDs];
	bool seenReport[kMaxReportIDs];
	for (int i = 0; i < kMaxReportIDs; i++) {
		bitCursor[i] = 0;
		maxBits[i] = 0;
		seenReport[i] = false;
	}
	CollectionFrame stack[8];
	int depth = 0;
	UInt32 reportIDs = 0;
	UInt32 report2Mask = 0;
	UInt32 offset = 0;
	bool parsedOK = true;

	if (!desc || !length) {
		return false;
	}
	while (offset < length && parsedOK) {
		UInt8 prefix = desc[offset++];
		if (prefix == 0xfe) {
			if (offset + 1 >= length) {
				parsedOK = false;
				break;
			}
			UInt8 dsize = desc[offset];
			offset += 2 + dsize;
			if (offset > length) {
				parsedOK = false;
			}
			continue;
		}
		UInt32 n = prefix & 3;
		if (n == 3) {
			n = 4;
		}
		if (offset + n > length) {
			parsedOK = false;
			break;
		}
		const UInt8 *dp = desc + offset;
		offset += n;
		UInt32 val = sweet_item_u32(dp, n);
		SInt32 sval = sweet_item_s32(dp, n);
		UInt32 type = (prefix >> 2) & 3;
		UInt32 tag = prefix >> 4;

		if (type == 1) {
			switch (tag) {
			case 0: usagePage = val; break;
			case 1: logicalMin = sval; break;
			case 2: logicalMax = sval; break;
			case 7: reportSize = val; break;
			case 8: reportID = val & 0xff; break;
			case 9: reportCount = val; break;
			default: break;
			}
			continue;
		}
		if (type == 2) {
			switch (tag) {
			case 0:
				if (usageCount < kMaxUsages) {
					usageList[usageCount++] = val;
				}
				break;
			case 1:
				usageMin = val;
				hasUsageMin = true;
				break;
			case 2:
				usageMax = val;
				hasUsageMax = true;
				break;
			default:
				break;
			}
			continue;
		}
		if (type != 0) {
			continue;
		}

		if (tag == 8) {
			if (reportID >= kMaxReportIDs) {
				parsedOK = false;
				break;
			}
			UInt64 bits64 = (UInt64)reportSize * reportCount;
			if (!bits64 || bits64 > 4096) {
				parsedOK = false;
				break;
			}
			UInt32 bits = (UInt32)bits64;
			UInt32 base = (reportID ? 8 : 0) + bitCursor[reportID];
			if (base + bits > 4096) {
				parsedOK = false;
				break;
			}
			bitCursor[reportID] += bits;
			if (base + bits > maxBits[reportID]) {
				maxBits[reportID] = base + bits;
			}
			if (!seenReport[reportID]) {
				seenReport[reportID] = true;
				reportIDs++;
			}
			bool constant = (val & 0x01) != 0;
			bool variable = (val & 0x02) != 0;
			if (!constant) {
				UInt32 count = variable ? reportCount : 1;
				for (UInt32 k = 0; k < count; k++) {
					UInt32 usage = 0;
					if (variable) {
						if (k < usageCount) {
							usage = usageList[k];
						} else if (hasUsageMin && hasUsageMax &&
						    usageMin + k >= usageMin && usageMin + k <= usageMax) {
							usage = usageMin + k;
						} else if (usageCount == 1) {
							usage = usageList[0];
						}
					} else if (hasUsageMin) {
						usage = usageMin;
					} else if (usageCount) {
						usage = usageList[0];
					}
					UInt32 etype = (usagePage == kHIDPage_Button) ?
					    kIOHIDElementTypeInput_Button : kIOHIDElementTypeInput_Misc;
					IOHIDElement *element = OSTypeAlloc(IOHIDElement);
					if (!element) {
						parsedOK = false;
						break;
					}
					if (!element->initWithValues(usagePage, usage, reportID,
					    base + k * reportSize, reportSize,
					    variable ? 1 : reportCount, logicalMin, logicalMax,
					    etype, 0, val)) {
						element->release();
						parsedOK = false;
						break;
					}
					fElements->setObject(element);
					element->release();
					if (reportID == 2 && usagePage == kHIDPage_Consumer) {
						switch (usage) {
						case kHIDUsage_Csmr_Menu: report2Mask |= 1; break;
						case kHIDUsage_Csmr_Power: report2Mask |= 2; break;
						case kHIDUsage_Csmr_VolumeIncrement: report2Mask |= 4; break;
						case kHIDUsage_Csmr_VolumeDecrement: report2Mask |= 8; break;
						default: break;
						}
					}
				}
			}
		} else if (tag == 10) {
			UInt32 ctype = val & 0xff;
			UInt32 cpage = usagePage;
			UInt32 cusage = 0;
			if (usageCount) {
				cusage = usageList[0];
			} else if (hasUsageMin) {
				cusage = usageMin;
			}
			if (ctype == kIOHIDElementCollectionTypeApplication && cusage) {
				addUsagePair(cpage, cusage);
			}
			if (depth < 8) {
				stack[depth].page = cpage;
				stack[depth].usage = cusage;
				stack[depth].type = ctype;
				depth++;
			}
		} else if (tag == 12) {
			if (depth > 0) {
				depth--;
			}
		}
		usageCount = 0;
		hasUsageMin = false;
		hasUsageMax = false;
		usageMin = 0;
		usageMax = 0;
	}
	if (!parsedOK || !fElements || !fElements->getCount() || !fUsagePairs ||
	    !fUsagePairs->getCount()) {
		IOLog("SWEET HID: IOHIDDevice parse descriptor failed ok=%d elems=%u pairs=%u\n",
		    parsedOK ? 1 : 0, fElements ? fElements->getCount() : 0,
		    fUsagePairs ? fUsagePairs->getCount() : 0);
		return false;
	}
	OSDictionary *primary = OSDynamicCast(OSDictionary, fUsagePairs->getObject(0));
	OSNumber *ppage = primary ? OSDynamicCast(OSNumber, primary->getObject(kIOHIDDeviceUsagePageKey)) : NULL;
	OSNumber *puse = primary ? OSDynamicCast(OSNumber, primary->getObject(kIOHIDDeviceUsageKey)) : NULL;
	fPrimaryUsagePage = ppage ? ppage->unsigned32BitValue() : 0;
	fPrimaryUsage = puse ? puse->unsigned32BitValue() : 0;
	fReportCount = reportIDs;
	UInt32 maxBytes = 0;
	for (UInt32 i = 0; i < kMaxReportIDs; i++) {
		UInt32 bytes = (maxBits[i] + 7) / 8;
		if (bytes > maxBytes) {
			maxBytes = bytes;
		}
	}
	fMaxInputReportSize = maxBytes;
	if (fReportCount < 2 || report2Mask != 0x0f ||
	    fPrimaryUsagePage != kHIDPage_GenericDesktop ||
	    fPrimaryUsage != kHIDUsage_GD_Keyboard) {
		IOLog("SWEET HID: IOHIDDevice descriptor mismatch reports=%u report2=0x%x primary=%u/%u\n",
		    fReportCount, (unsigned)report2Mask, (unsigned)fPrimaryUsagePage,
		    (unsigned)fPrimaryUsage);
		return false;
	}
	IOLog("SWEET HID: IOHIDDevice parse descriptor ok elements=%u reports=%u pairs=%u primary=%u/%u report2=0x%x maxIn=%u\n",
	    fElements->getCount(), (unsigned)fReportCount, fUsagePairs->getCount(),
	    (unsigned)fPrimaryUsagePage, (unsigned)fPrimaryUsage, (unsigned)report2Mask,
	    (unsigned)fMaxInputReportSize);
	return true;
}

void
IOHIDDevice::publishDeviceProperties()
{
	sweet_set_string_prop(this, kIOHIDTransportKey, newTransportString());
	sweet_set_string_prop(this, kIOHIDManufacturerKey, newManufacturerString());
	sweet_set_string_prop(this, kIOHIDProductKey, newProductString());
	sweet_set_number_prop(this, kIOHIDVendorIDKey, newVendorIDNumber());
	sweet_set_number_prop(this, kIOHIDProductIDKey, newProductIDNumber());
	sweet_set_number_prop(this, kIOHIDVersionNumberKey, newVersionNumber());
	sweet_set_number_prop(this, kIOHIDLocationIDKey, newLocationIDNumber());
	sweet_set_number_prop(this, kIOHIDReportIntervalKey, newReportIntervalNumber());
	sweet_set_number_prop(this, kIOHIDPrimaryUsagePageKey, newPrimaryUsagePageNumber());
	sweet_set_number_prop(this, kIOHIDPrimaryUsageKey, newPrimaryUsageNumber());
	setProperty(kIOHIDVendorIDSourceKey, (UInt32)0, 32);
	setProperty(kIOHIDCountryCodeKey, (UInt32)0, 32);
	setProperty(kIOHIDMaxInputReportSizeKey, fMaxInputReportSize, 32);
	setProperty(kIOHIDMaxOutputReportSizeKey, (UInt32)0, 32);
	setProperty(kIOHIDMaxFeatureReportSizeKey, (UInt32)0, 32);
	if (fUsagePairs) {
		setProperty(kIOHIDDeviceUsagePairsKey, fUsagePairs);
	}
}

bool
IOHIDDevice::start(IOService *provider)
{
	OSData *desc = NULL;

	if (!IOService::start(provider)) {
		return false;
	}
	fLock = IOLockAlloc();
	if (!fLock) {
		return false;
	}
	fElements = OSArray::withCapacity(16);
	fUsagePairs = OSArray::withCapacity(2);
	if (!fElements || !fUsagePairs) {
		return false;
	}
	if (!handleStart(provider)) {
		return false;
	}
	if (!newReportDescriptor(&desc) || !desc) {
		IOLog("SWEET HID: IOHIDDevice newReportDescriptor failed\n");
		return false;
	}
	setProperty(kIOHIDReportDescriptorKey, desc);
	bool ok = parseReportDescriptor((const UInt8 *)desc->getBytesNoCopy(),
	    (UInt32)desc->getLength());
	desc->release();
	if (!ok) {
		return false;
	}
	publishDeviceProperties();
	fReadyForInputReports = true;
	registerService();
	IOLog("SWEET HID: IOHIDDevice %s registered\n", getName());
	if (!createInterface()) {
		return false;
	}
	return true;
}

bool
IOHIDDevice::createInterface()
{
	if (fInterface) {
		return true;
	}
	IOHIDInterface *iface = OSTypeAlloc(IOHIDInterface);
	if (!iface) {
		return false;
	}
	if (!iface->initWithDevice(this, fElements)) {
		iface->release();
		return false;
	}
	if (!iface->attach(this)) {
		iface->release();
		return false;
	}
	if (!iface->start(this)) {
		iface->detach(this);
		iface->release();
		return false;
	}
	fInterface = iface;
	iface->retain();
	IOLog("SWEET HID: IOHIDDevice interface attached\n");
	return true;
}

IOReturn
IOHIDDevice::handleReport(IOMemoryDescriptor *report, IOHIDReportType reportType,
    IOOptionBits options)
{
	AbsoluteTime timeStamp;

	clock_get_uptime(&timeStamp);
	return handleReportWithTime(timeStamp, report, reportType, options);
}

IOReturn
IOHIDDevice::handleReportWithTime(AbsoluteTime timeStamp, IOMemoryDescriptor *report,
    IOHIDReportType reportType, IOOptionBits options)
{
	UInt8 stackBuf[64];
	const UInt8 *data = NULL;
	UInt8 reportID;

	if (!report || reportType != kIOHIDReportTypeInput) {
		return kIOReturnBadArgument;
	}
	if (!fReadyForInputReports || !fElements || !fLock) {
		return kIOReturnOffline;
	}
	IOByteCount length = report->getLength();
	if (!length || length > 256) {
		return kIOReturnBadArgument;
	}
	IOBufferMemoryDescriptor *bmd = OSDynamicCast(IOBufferMemoryDescriptor, report);
	if (bmd) {
		data = (const UInt8 *)bmd->getBytesNoCopy();
	} else {
		if (length > sizeof(stackBuf)) {
			return kIOReturnBadArgument;
		}
		if (report->readBytes(0, stackBuf, (UInt32)length) != length) {
			return kIOReturnError;
		}
		data = stackBuf;
	}
	if (!data) {
		return kIOReturnError;
	}
	reportID = (fReportCount > 1) ? data[0] : 0;
	bool anyChanged = false;
	IOLockLock(fLock);
	for (unsigned int i = 0; i < fElements->getCount(); i++) {
		IOHIDElement *element = OSDynamicCast(IOHIDElement, fElements->getObject(i));
		bool changed = false;
		if (element && element->processReport(reportID, data,
		    (UInt32)length * 8, timeStamp, &changed) && changed) {
			anyChanged = true;
		}
	}
	IOLockUnlock(fLock);
	IOLog("SWEET HID: IOHIDDevice handleReport id=%u len=%u changed=%d\n",
	    (unsigned)reportID, (unsigned)length, anyChanged ? 1 : 0);
	if (fInterface && !(options & kIOHIDReportOptionNotInterrupt)) {
		fInterface->handleInterruptReport(timeStamp, report, reportType, reportID);
	}
	return kIOReturnSuccess;
}

void
IOHIDDevice::free(void)
{
	OSSafeReleaseNULL(fInterface);
	OSSafeReleaseNULL(fElements);
	OSSafeReleaseNULL(fUsagePairs);
	if (fLock) {
		IOLockFree(fLock);
		fLock = NULL;
	}
	IOService::free();
}

bool
IOHIDInterface::initWithDevice(IOHIDDevice *owner, OSArray *elements)
{
	if (!IOService::init()) {
		return false;
	}
	fOwner = owner;
	if (fOwner) {
		fOwner->retain();
	}
	fElements = elements;
	if (fElements) {
		fElements->retain();
	}
	fDriver = NULL;
	return true;
}

bool
IOHIDInterface::start(IOService *provider)
{
	if (!IOService::start(provider)) {
		return false;
	}
	if (!fOwner) {
		return false;
	}
	sweet_copy_prop(this, fOwner, kIOHIDTransportKey);
	sweet_copy_prop(this, fOwner, kIOHIDVendorIDKey);
	sweet_copy_prop(this, fOwner, kIOHIDVendorIDSourceKey);
	sweet_copy_prop(this, fOwner, kIOHIDProductIDKey);
	sweet_copy_prop(this, fOwner, kIOHIDVersionNumberKey);
	sweet_copy_prop(this, fOwner, kIOHIDManufacturerKey);
	sweet_copy_prop(this, fOwner, kIOHIDProductKey);
	sweet_copy_prop(this, fOwner, kIOHIDSerialNumberKey);
	sweet_copy_prop(this, fOwner, kIOHIDLocationIDKey);
	sweet_copy_prop(this, fOwner, kIOHIDCountryCodeKey);
	sweet_copy_prop(this, fOwner, kIOHIDReportIntervalKey);
	sweet_copy_prop(this, fOwner, kIOHIDPrimaryUsagePageKey);
	sweet_copy_prop(this, fOwner, kIOHIDPrimaryUsageKey);
	sweet_copy_prop(this, fOwner, kIOHIDDeviceUsagePairsKey);
	sweet_copy_prop(this, fOwner, kIOHIDReportDescriptorKey);
	sweet_copy_prop(this, fOwner, kIOHIDMaxInputReportSizeKey);
	sweet_copy_prop(this, fOwner, kIOHIDMaxOutputReportSizeKey);
	sweet_copy_prop(this, fOwner, kIOHIDMaxFeatureReportSizeKey);
	sweet_copy_prop(this, fOwner, kIOHIDBuiltInKey);
	sweet_copy_prop(this, fOwner, kIOHIDDisplayIntegratedKey);
	sweet_copy_prop(this, fOwner, kIOHIDAuthenticatedDeviceKey);
	sweet_copy_prop(this, fOwner, "HIDDefaultBehavior");
	registerService();
	IOLog("SWEET HID: IOHIDInterface registered\n");
	return createEventDriver();
}

bool
IOHIDInterface::createEventDriver()
{
	IOHIDEventDriver *driver = OSTypeAlloc(IOHIDEventDriver);
	if (!driver) {
		return false;
	}
	if (!driver->init()) {
		driver->release();
		return false;
	}
	if (!driver->attach(this)) {
		driver->release();
		return false;
	}
	fDriver = driver;
	if (!driver->start(this)) {
		fDriver = NULL;
		driver->detach(this);
		driver->release();
		return false;
	}
	driver->retain();
	return true;
}

bool
IOHIDInterface::open(IOHIDEventDriver *client)
{
	if (!client || (fDriver && client != fDriver)) {
		return false;
	}
	IOLog("SWEET HID: IOHIDEventDriver opened IOHIDInterface\n");
	return true;
}

void
IOHIDInterface::handleInterruptReport(AbsoluteTime timeStamp, IOMemoryDescriptor *report,
    IOHIDReportType reportType, UInt32 reportID)
{
	if (fDriver) {
		fDriver->handleInterruptReport(timeStamp, report, reportType, reportID);
	}
}

void
IOHIDInterface::free(void)
{
	OSSafeReleaseNULL(fDriver);
	OSSafeReleaseNULL(fElements);
	OSSafeReleaseNULL(fOwner);
	IOService::free();
}

UInt32
IOHIDEventDriver::getPrimaryUsagePage()
{
	if (fInterface && fInterface->getOwner()) {
		return fInterface->getOwner()->getPrimaryUsagePage();
	}
	return kHIDPage_GenericDesktop;
}

UInt32
IOHIDEventDriver::getPrimaryUsage()
{
	if (fInterface && fInterface->getOwner()) {
		return fInterface->getOwner()->getPrimaryUsage();
	}
	return kHIDUsage_GD_Keyboard;
}

OSString *
IOHIDEventDriver::getTransport()
{
	return OSString::withCString("SPU");
}

OSString *
IOHIDEventDriver::getProduct()
{
	if (fInterface && fInterface->getOwner()) {
		OSObject *obj = fInterface->getOwner()->copyProperty(kIOHIDProductKey);
		OSString *str = OSDynamicCast(OSString, obj);
		if (str) {
			return str;
		}
		OSSafeReleaseNULL(obj);
	}
	return OSString::withCString("Sweet HID Buttons");
}

UInt32
IOHIDEventDriver::getVendorID()
{
	return 0x05ac;
}

UInt32
IOHIDEventDriver::getProductID()
{
	return 1;
}

UInt32
IOHIDEventDriver::getReportInterval()
{
	return 8000;
}

bool
IOHIDEventDriver::parseElements(OSArray *elements)
{
	if (!elements || !fKeyboardElements) {
		return false;
	}
	UInt32 total = elements->getCount();
	UInt32 keyboardCount = 0;
	UInt32 consumerCount = 0;

	for (unsigned int i = 0; i < total; i++) {
		IOHIDElement *element = OSDynamicCast(IOHIDElement, elements->getObject(i));
		if (!element) {
			continue;
		}
		if (element->getType() == kIOHIDElementTypeCollection) {
			continue;
		}
		UInt32 page = element->getUsagePage();
		UInt32 usage = element->getUsage();
		if (usage == 0) {
			continue;
		}
		bool store = false;
		switch (page) {
		case kHIDPage_GenericDesktop:
			switch (usage) {
			case kHIDUsage_GD_SystemPowerDown:
			case kHIDUsage_GD_SystemSleep:
			case kHIDUsage_GD_SystemWakeUp:
			case kHIDUsage_GD_SystemContextMenu:
			case kHIDUsage_GD_SystemMainMenu:
			case kHIDUsage_GD_SystemAppMenu:
			case kHIDUsage_GD_DPadUp:
			case kHIDUsage_GD_DPadDown:
			case kHIDUsage_GD_DPadRight:
			case kHIDUsage_GD_DPadLeft:
				store = true;
				break;
			default:
				break;
			}
			break;
		case kHIDPage_KeyboardOrKeypad:
			if (usage < kHIDUsage_KeyboardA || usage > kHIDUsage_KeyboardRightGUI) {
				break;
			}
			fKeyboardDevice = true;
			switch (usage) {
			case kHIDUsage_KeyboardLeftControl:
				fSupportedModifiers |= NX_CONTROLMASK | NX_DEVICELCTLKEYMASK;
				break;
			case kHIDUsage_KeyboardLeftShift:
				fSupportedModifiers |= NX_SHIFTMASK | NX_DEVICELSHIFTKEYMASK;
				break;
			case kHIDUsage_KeyboardLeftAlt:
				fSupportedModifiers |= NX_ALTERNATEMASK | NX_DEVICELALTKEYMASK;
				break;
			case kHIDUsage_KeyboardLeftGUI:
				fSupportedModifiers |= NX_COMMANDMASK | NX_DEVICELCMDKEYMASK;
				break;
			case kHIDUsage_KeyboardRightControl:
				fSupportedModifiers |= NX_CONTROLMASK | NX_DEVICERCTLKEYMASK;
				break;
			case kHIDUsage_KeyboardRightShift:
				fSupportedModifiers |= NX_SHIFTMASK | NX_DEVICERSHIFTKEYMASK;
				break;
			case kHIDUsage_KeyboardRightAlt:
				fSupportedModifiers |= NX_ALTERNATEMASK | NX_DEVICERALTKEYMASK;
				break;
			case kHIDUsage_KeyboardRightGUI:
				fSupportedModifiers |= NX_COMMANDMASK | NX_DEVICERCMDKEYMASK;
				break;
			case kHIDUsage_KeyboardEscape:
				fEscKeySupported = true;
				break;
			default:
				break;
			}
			store = true;
			keyboardCount++;
			break;
		case kHIDPage_Consumer:
			if (usage == kHIDUsage_Csmr_ACKeyboardLayoutSelect) {
				setProperty(kIOHIDSupportsGlobeKeyKey, kOSBooleanTrue);
			}
			store = true;
			consumerCount++;
			break;
		case kHIDPage_Telephony:
		case kHIDPage_CameraControl:
			store = true;
			break;
		default:
			break;
		}
		if (store) {
			fKeyboardElements->setObject(element);
		}
	}
	IOLog("SWEET HID: IOHIDEventDriver parseElements total=%u keyboard=%u consumer=%u stored=%u\n",
	    (unsigned)total, (unsigned)keyboardCount, (unsigned)consumerCount,
	    fKeyboardElements->getCount());
	return true;
}

bool
IOHIDEventDriver::start(IOService *provider)
{
	fInterface = OSDynamicCast(IOHIDInterface, provider);
	if (!fInterface) {
		return false;
	}
	fKeyboardDevice = false;
	fEscKeySupported = false;
	fSupportedModifiers = 0;
	fReadyForInputReports = false;
	if (!IOHIDEventService::start(provider)) {
		return false;
	}
	if (!fInterface->open(this)) {
		return false;
	}
	fKeyboardElements = OSArray::withCapacity(8);
	if (!fKeyboardElements) {
		return false;
	}
	OSArray *elements = fInterface->createMatchingElements();
	if (!parseElements(elements)) {
		return false;
	}
	sweet_copy_prop(this, fInterface, kIOHIDDisplayIntegratedKey);
	sweet_copy_prop(this, fInterface, kIOHIDBuiltInKey);
	sweet_copy_prop(this, fInterface, kIOHIDAuthenticatedDeviceKey);
	setProperty(kIOHIDKeyboardSupportedModifiersKey, fSupportedModifiers, 32);
	setProperty("HIDKeyboardKeysDefined", kOSBooleanTrue);
	setProperty(kIOHIDKeyboardSupportsEscKey, fEscKeySupported ? kOSBooleanTrue : kOSBooleanFalse);
	setProperty(kIOHIDStandardTypeKey, (UInt32)kIOHIDStandardTypeANSI, 32);
	IOLog("SWEET HID: IOHIDEventDriver properties keyboard=%d modifiers=0x%x esc=%d\n",
	    fKeyboardDevice ? 1 : 0, (unsigned)fSupportedModifiers, fEscKeySupported ? 1 : 0);
	fReadyForInputReports = true;
	registerService();
	IOLog("SWEET HID: IOHIDEventDriver registered elements=%u\n",
	    fKeyboardElements->getCount());
	return true;
}

void
IOHIDEventDriver::free(void)
{
	OSSafeReleaseNULL(fKeyboardElements);
	IOHIDEventService::free();
}

void
IOHIDEventDriver::dispatchKeyboardEvent(AbsoluteTime timeStamp, UInt32 usagePage,
    UInt32 usage, UInt32 value, UInt8 pressCount, Boolean longPress, UInt8 clickSpeed,
    IOOptionBits options)
{
	if (!fReadyForInputReports) {
		return;
	}
	IOHIDEvent *event = IOHIDEvent::keyboardEvent(timeStamp, usagePage, usage,
	    value != 0, pressCount, longPress, clickSpeed, options);
	if (!event) {
		IOLog("SWEET HID: IOHIDEventDriver key 0x%x event alloc failed\n", (unsigned)usage);
		return;
	}
	/* 0282: down events are PhaseBegan (1), up events are PhaseEnded (4). */
	event->setPhase(value ? kIOHIDEventPhaseBegan : kIOHIDEventPhaseEnded);
	IOLog("SWEET HID: IOHIDEventDriver key page=0x%x usage=0x%x down=%u press=%u phase=%u (%u clients)\n",
	    (unsigned)usagePage, (unsigned)usage, value ? 1 : 0, (unsigned)pressCount,
	    (unsigned)event->getPhase(), _clients ? _clients->getCount() : 0);
	dispatchEvent(event);
	event->release();
}

void
IOHIDEventDriver::handleInterruptReport(AbsoluteTime timeStamp, IOMemoryDescriptor *report,
    IOHIDReportType reportType, UInt32 reportID)
{
	(void)report;
	if (!fReadyForInputReports || reportType != kIOHIDReportTypeInput ||
	    !fKeyboardElements) {
		return;
	}
	IOLog("SWEET HID: IOHIDEventDriver report id=%u ts=0x%llx\n", (unsigned)reportID,
	    (unsigned long long)timeStamp);
	for (unsigned int i = 0; i < fKeyboardElements->getCount(); i++) {
		IOHIDElement *element = OSDynamicCast(IOHIDElement, fKeyboardElements->getObject(i));
		if (!element || element->getReportID() != reportID) {
			continue;
		}
		if (element->getTimeStamp() != timeStamp) {
			continue;
		}
		UInt32 previous = element->getPreviousValue() != 0;
		UInt32 value = element->getValue() != 0;
		if (value == previous) {
			continue;
		}
		dispatchKeyboardEvent(timeStamp, element->getUsagePage(), element->getUsage(),
		    value, 1, 0, 0, 0);
	}
}

/*
 * 0280: SweetHIDButtons is a real IOHIDDevice subclass (report 2 bit0 Menu,
 * bit1 Power, bit2 Volume+, bit3 Volume-). HIDDefaultBehavior=true lets the
 * IOHIDInterface child match the IOHIDEventDriver, which parses the
 * descriptor and turns report 2 into standard Consumer keyboard events.
 */
class SweetHIDButtons : public IOHIDDevice {
	OSDeclareDefaultStructors(SweetHIDButtons);
public:
	virtual bool start(IOService *provider) APPLE_KEXT_OVERRIDE;
	virtual bool newReportDescriptor(OSData **descriptor) APPLE_KEXT_OVERRIDE;
	virtual OSString *newProductString() const APPLE_KEXT_OVERRIDE;
	void key(UInt32 usage, bool down);
private:
	static void testFired(OSObject *owner, IOTimerEventSource *sender);
	static void reportFired(OSObject *owner, IOTimerEventSource *sender);
	IOTimerEventSource *fTest;
	UInt32 fTestSecs;
	UInt32 fTestCount;
	UInt8 fButtons;
	uint64_t fDownTime[4];
	IOTimerEventSource *fReportTimer;
	UInt8 fReported;
};
OSDefineMetaClassAndStructors(SweetHIDButtons, IOHIDDevice);

/*
 * Touch screen: digitizer collection events with finger children,
 * coordinates normalized to 0..1 like IOHIDEventDriver produces for
 * absolute digitizers.
 */
#define SWEET_TOUCH_FINGERS 10
/*
 * Contacts that start this close to a panel edge (pixels, ~3 mm) carry
 * kIOHIDDigitizerEventFromEdgeTip for their whole life, as Apple's touch
 * firmware reports them. UIKit derives UITouch's edge type from that bit
 * (_UIEventHIDTouchEdgeTypeForHIDEvent); without it there is no home or
 * app-switcher gesture.
 */
#define SWEET_TOUCH_EDGE_PX 48
/*
 * The bottom edge (home / app-switcher swipe) gets a wider band, about the
 * iPhone X home-indicator area: our first sample of a fast flick arrives
 * several ms after touch-down, when the finger has already left 48 px.
 */
#define SWEET_TOUCH_EDGE_BOTTOM_PX 110
class SweetHIDTouch : public IOHIDEventService {
	OSDeclareDefaultStructors(SweetHIDTouch);
public:
	virtual bool start(IOService *provider) APPLE_KEXT_OVERRIDE;
	void touch(int finger, bool down, int x, int y);
protected:
	virtual UInt32 getPrimaryUsagePage() APPLE_KEXT_OVERRIDE { return kHIDPage_Digitizer; }
	virtual UInt32 getPrimaryUsage() APPLE_KEXT_OVERRIDE { return kHIDUsage_Dig_TouchScreen; }
	virtual UInt32 getProductID() APPLE_KEXT_OVERRIDE { return 2; }
private:
	IOLock *fLock;
	int fLogicalW, fLogicalH, fOffX, fOffY;
	int fPanelW, fPanelH;
	int fScale, fScaleXNum, fScaleXDen, fScaleYNum, fScaleYDen, fPadX, fPadY;
	bool fDown[SWEET_TOUCH_FINGERS];
	bool fEdge[SWEET_TOUCH_FINGERS];
	IOFixed fX[SWEET_TOUCH_FINGERS];
	IOFixed fY[SWEET_TOUCH_FINGERS];
};
OSDefineMetaClassAndStructors(SweetHIDTouch, IOHIDEventService);

static SweetHIDButtons *gSweetButtons;
static SweetHIDTouch *gSweetTouch;

bool
SweetHIDButtons::newReportDescriptor(OSData **descriptor)
{
	/* 0280: standard Keyboard collection + Consumer report 2 bits. */
	static const unsigned char reportDescriptor[] = {
	    0x05, 0x01, 0x09, 0x06, 0xa1, 0x01,
	    0x85, 0x01,
	    0x05, 0x07, 0x19, 0xe0, 0x29, 0xe7, 0x15, 0x00, 0x25, 0x01,
	    0x75, 0x01, 0x95, 0x08, 0x81, 0x02,
	    0x75, 0x08, 0x95, 0x01, 0x81, 0x03,
	    0x19, 0x00, 0x29, 0x65, 0x15, 0x00, 0x25, 0x65,
	    0x75, 0x08, 0x95, 0x06, 0x81, 0x00,
	    0x85, 0x02, 0x05, 0x0c, 0x09, 0x40, 0x09, 0x30, 0x09, 0xe9, 0x09, 0xea,
	    0x15, 0x00, 0x25, 0x01,
	    0x75, 0x01, 0x95, 0x04, 0x81, 0x02,
	    0x75, 0x04, 0x95, 0x01, 0x81, 0x03,
	    0xc0,
	};
	if (!descriptor) {
		return false;
	}
	*descriptor = OSData::withBytes(reportDescriptor, sizeof(reportDescriptor));
	return *descriptor != NULL;
}

OSString *
SweetHIDButtons::newProductString() const
{
	return OSString::withCString("Sweet HID Buttons");
}

bool
SweetHIDButtons::start(IOService *provider)
{
	fTest = NULL;
	fTestSecs = 0;
	fTestCount = 0;
	fButtons = 0;
	fReportTimer = NULL;
	fReported = 0;
	for (int i = 0; i < 4; i++) {
		fDownTime[i] = 0;
	}
	IOWorkLoop *workLoop = getWorkLoop();
	fReportTimer = IOTimerEventSource::timerEventSource(this, &SweetHIDButtons::reportFired);
	if (!fReportTimer || !workLoop ||
	    workLoop->addEventSource(fReportTimer) != kIOReturnSuccess) {
		IOLog("SWEET HID: button report timer init failed\n");
		return false;
	}
	/* 0280: NativeHidInput pattern: HIDDefaultBehavior before IOHIDDevice::start. */
	setProperty("HIDDefaultBehavior", kOSBooleanTrue);
	setProperty(kIOHIDBuiltInKey, kOSBooleanTrue);
	setProperty("DisplayIntegrated", kOSBooleanTrue);
	setProperty(kIOHIDAuthenticatedDeviceKey, kOSBooleanTrue);
	if (!IOHIDDevice::start(provider)) {
		return false;
	}
	if (PE_parse_boot_argn("sweethidtest", &fTestSecs, sizeof(fTestSecs)) && fTestSecs) {
		fTest = IOTimerEventSource::timerEventSource(this, &SweetHIDButtons::testFired);
		if (fTest && workLoop->addEventSource(fTest) == kIOReturnSuccess) {
			fTest->setTimeoutMS(fTestSecs * 1000);
		}
	}
	gSweetButtons = this;
	IOLog("SWEET HID: buttons registered (test every %u s)\n", fTestSecs);
	return true;
}

void
SweetHIDButtons::key(UInt32 usage, bool down)
{
	int idx;

	switch (usage) {
	case kHIDUsage_Csmr_Menu:            idx = 0; break;
	case kHIDUsage_Csmr_Power:           idx = 1; break;
	case kHIDUsage_Csmr_VolumeIncrement: idx = 2; break;
	case kHIDUsage_Csmr_VolumeDecrement: idx = 3; break;
	default:
		IOLog("SWEET HID: key 0x%x %s unsupported\n", (unsigned)usage, down ? "down" : "up");
		return;
	}
	/*
	 * 0281: never sleep or dispatch in the key-scanning thread. A down
	 * starts an 80 ms forced-release pulse on the workloop timer; the
	 * hardware release edge is intentionally ignored because the timer
	 * always sends bits=0x0 and resets the bitmask/state at 80 ms.
	 */
	if (!down) {
		return;
	}
	UInt8 bit = (UInt8)(1u << idx);
	uint64_t now = mach_absolute_time();
	IOLockLock(fLock);
	fButtons = (UInt8)(fButtons | bit);
	fDownTime[idx] = now;
	IOLockUnlock(fLock);
	if (fReportTimer) {
		fReportTimer->setTimeoutMS(1);
	}
}

void
SweetHIDButtons::reportFired(OSObject *owner, IOTimerEventSource *sender)
{
	SweetHIDButtons *self = (SweetHIDButtons *)owner;
	static const UInt32 usages[4] = {
		kHIDUsage_Csmr_Menu, kHIDUsage_Csmr_Power,
		kHIDUsage_Csmr_VolumeIncrement, kHIDUsage_Csmr_VolumeDecrement,
	};
	uint64_t now = mach_absolute_time();
	UInt8 previous;
	UInt8 desired = 0;
	UInt8 changed;
	UInt32 waitMs = 0;

	if (!self || !self->fLock) {
		return;
	}
	IOLockLock(self->fLock);
	previous = self->fReported;
	for (int i = 0; i < 4; i++) {
		UInt8 bit = (UInt8)(1u << i);
		if (!(self->fButtons & bit)) {
			continue;
		}
		uint64_t start = self->fDownTime[i];
		uint64_t elapsed_ns = 0;
		if (start && now >= start) {
			absolutetime_to_nanoseconds(now - start, &elapsed_ns);
		} else {
			elapsed_ns = 80000000ULL;
		}
		if (elapsed_ns < 80000000ULL) {
			desired |= bit;
			uint64_t remain_ns = 80000000ULL - elapsed_ns;
			UInt32 remain_ms = (UInt32)((remain_ns + 999999ULL) / 1000000ULL);
			if (remain_ms < 1) {
				remain_ms = 1;
			}
			if (waitMs == 0 || remain_ms < waitMs) {
				waitMs = remain_ms;
			}
		} else {
			self->fButtons = (UInt8)(self->fButtons & ~bit);
			self->fDownTime[i] = 0;
			uint64_t held_ms = elapsed_ns / 1000000ULL;
			IOLog("SWEET HID: key 0x%x up after %llu ms (min 80)\n",
			    (unsigned)usages[i], (unsigned long long)held_ms);
		}
	}
	changed = (UInt8)(previous ^ desired);
	for (int i = 0; i < 4 && changed; i++) {
		UInt8 bit = (UInt8)(1u << i);
		if (!(changed & bit)) {
			continue;
		}
		if (desired & bit) {
			IOLog("SWEET HID: key 0x%x down bits=0x%x -> handleReport\n",
			    (unsigned)usages[i], (unsigned)desired);
		} else {
			IOLog("SWEET HID: key 0x%x up bits=0x%x -> handleReport\n",
			    (unsigned)usages[i], (unsigned)desired);
		}
	}
	if (changed) {
		self->fReported = desired;
	}
	IOLockUnlock(self->fLock);

	if (waitMs && sender) {
		sender->setTimeoutMS(waitMs);
	}
	if (!changed || !self->fReadyForInputReports) {
		return;
	}
	UInt8 report[2] = { 2, desired };
	IOBufferMemoryDescriptor *buffer = IOBufferMemoryDescriptor::withBytes(report,
	    sizeof(report), kIODirectionOut);
	if (!buffer) {
		IOLog("SWEET HID: handleReport id=2 alloc failed bits=0x%x\n", (unsigned)desired);
		return;
	}
	IOReturn kr = self->handleReport(buffer, kIOHIDReportTypeInput, 0);
	if (kr != kIOReturnSuccess) {
		IOLog("SWEET HID: handleReport id=2 failed bits=0x%x kr=0x%x\n",
		    (unsigned)desired, (unsigned)kr);
	}
	buffer->release();
}

void
SweetHIDButtons::testFired(OSObject *owner, IOTimerEventSource *sender)
{
	SweetHIDButtons *self = (SweetHIDButtons *)owner;

	/*
	 * Home (Menu) press, then the release 100 ms later; Setup's "Hello"
	 * screen waits for it. Even counts press, odd counts release.
	 */
	bool press = (self->fTestCount & 1) == 0;
	self->key(kHIDUsage_Csmr_Menu, press);
	if (++self->fTestCount < 60) {
		sender->setTimeoutMS(press ? 100 : self->fTestSecs * 1000);
	}
}

bool
SweetHIDTouch::start(IOService *provider)
{
	fLock = IOLockAlloc();
	if (!fLock || !IOHIDEventService::start(provider)) {
		return false;
	}
	int native = 0;
	PE_Video video;
	PE_parse_boot_argn("sweetfb_native", &native, sizeof(native));
	/* Touch coordinates are panel pixels: sweet 1080x2400, beryllium 1080x2246. */
	PE_current_console(&video);
	fPanelW = video.v_width ? (int)video.v_width : 1080;
	fPanelH = video.v_height ? (int)video.v_height : 2400;
	int canvasW = 1125, canvasH = 2436;
	sweet_canvas_size(&canvasW, &canvasH);
	fLogicalW = native ? fPanelW : canvasW;
	fLogicalH = native ? fPanelH : canvasH;
	fOffX = (fLogicalW - fPanelW) / 2;
	fOffY = (fLogicalH - fPanelH) / 2;
	/* Same mapping as AppleCLCD (sweetfb_scale, SweetFramebuffer.cpp). */
	fScale = 0;
	PE_parse_boot_argn("sweetfb_scale", &fScale, sizeof(fScale));
	if (native || fScale > 2) {
		fScale = 0;
	}
	if (!native && fScale == 0 && (fLogicalW < fPanelW || fLogicalH < fPanelH)) {
		fScale = 1;     /* as AppleCLCD: a smaller canvas is scaled up */
	}
	if (fScale == 1) {
		if ((int64_t)fPanelH * fLogicalW <= (int64_t)fPanelW * fLogicalH) {
			fScaleXNum = fScaleYNum = fPanelH;
			fScaleXDen = fScaleYDen = fLogicalH;
		} else {
			fScaleXNum = fScaleYNum = fPanelW;
			fScaleXDen = fScaleYDen = fLogicalW;
		}
	} else if (fScale == 2) {
		fScaleXNum = fPanelW;
		fScaleXDen = fLogicalW;
		fScaleYNum = fPanelH;
		fScaleYDen = fLogicalH;
	}
	if (fScale != 0) {
		fPadX = (int)(fPanelW - (int64_t)fLogicalW * fScaleXNum / fScaleXDen) / 2;
		fPadY = (int)(fPanelH - (int64_t)fLogicalH * fScaleYNum / fScaleYDen) / 2;
	}
	/* The digitizer covers the main display (backboardd maps it 1:1). */
	setProperty("DisplayIntegrated", kOSBooleanTrue);
	setProperty("SurfaceWidth", (unsigned long long)(68 << 16), 32);	/* mm, 16.16 */
	setProperty("SurfaceHeight", (unsigned long long)(151 << 16), 32);
	gSweetTouch = this;
	registerService();
	IOLog("SWEET HID: touch registered\n");
	return true;
}

void
SweetHIDTouch::touch(int finger, bool down, int x, int y)
{
	uint64_t now = mach_absolute_time();
	IOHIDEvent *collection;
	bool any = false;

	if (finger < 0 || finger >= SWEET_TOUCH_FINGERS) {
		return;
	}
	x = x < 0 ? 0 : (x > fPanelW - 1 ? fPanelW - 1 : x);
	y = y < 0 ? 0 : (y > fPanelH - 1 ? fPanelH - 1 : y);

	IOLockLock(fLock);
	bool was = fDown[finger];
	/* Panel pixels -> the presented 1125x2436 display (SweetFramebuffer.cpp). */
	IOFixed nx, ny;
	if (fScale != 0) {
		/* inverse of AppleCLCD::presentScaled: panel -> logical, normalised */
		int64_t lx = (int64_t)(x - fPadX) * fScaleXDen / fScaleXNum;
		int64_t ly = (int64_t)(y - fPadY) * fScaleYDen / fScaleYNum;
		lx = lx < 0 ? 0 : (lx >= fLogicalW ? fLogicalW - 1 : lx);
		ly = ly < 0 ? 0 : (ly >= fLogicalH ? fLogicalH - 1 : ly);
		nx = (IOFixed)((lx << 16) / fLogicalW);
		ny = (IOFixed)((ly << 16) / fLogicalH);
	} else {
		nx = (IOFixed)(((int64_t)(x + fOffX) << 16) / fLogicalW);
		ny = (IOFixed)(((int64_t)(y + fOffY) << 16) / fLogicalH);
	}
	bool moved = down && (nx != fX[finger] || ny != fY[finger]);
	if (was == down && !moved) {
		IOLockUnlock(fLock);
		return;
	}
	if (!was && down) {
		fEdge[finger] = x < SWEET_TOUCH_EDGE_PX || x > fPanelW - 1 - SWEET_TOUCH_EDGE_PX ||
		    y < SWEET_TOUCH_EDGE_PX || y > fPanelH - 1 - SWEET_TOUCH_EDGE_BOTTOM_PX;
	}

	collection = IOHIDEvent::digitizerEvent(now, 0, kIOHIDDigitizerTransducerTypeHand, false, 0, 0, 0);
	if (!collection) {
		IOLockUnlock(fLock);
		return;
	}
	collection->setIntegerValue(kIOHIDEventFieldDigitizerCollection, TRUE);

	UInt32 cmask = 0;
	for (int i = 0; i < SWEET_TOUCH_FINGERS; i++) {
		bool d = (i == finger) ? down : fDown[i];
		if (i != finger && !d) {
			continue;
		}
		IOFixed fx = (i == finger && down) ? nx : fX[i];
		IOFixed fy = (i == finger && down) ? ny : fY[i];
		IOHIDEvent *child = IOHIDEvent::digitizerEvent(now, (UInt32)i + 2, kIOHIDDigitizerTransducerTypeFinger,
		    d, d ? 1 : 0, fx, fy);
		if (!child) {
			continue;
		}
		UInt32 mask = fEdge[i] ? kIOHIDDigitizerEventFromEdgeTip : 0;
		if (i == finger) {
			if (was != down) {
				mask |= kIOHIDDigitizerEventTouch | kIOHIDDigitizerEventRange;
			}
			if (moved) {
				mask |= kIOHIDDigitizerEventPosition;
			}
			if (!was && down) {
				mask |= kIOHIDDigitizerEventIdentity;
			}
		}
		child->setIntegerValue(kIOHIDEventFieldDigitizerIndex, i);
		child->setIntegerValue(kIOHIDEventFieldDigitizerIdentity, i + 2);
		child->setIntegerValue(kIOHIDEventFieldDigitizerTouch, d);
		child->setIntegerValue(kIOHIDEventFieldDigitizerEventMask, mask);
		collection->appendChild(child);
		child->release();
		cmask |= mask;
		any |= d;
	}
	fDown[finger] = down;
	if (down) {
		fX[finger] = nx;
		fY[finger] = ny;
	}
	collection->setFixedValue(kIOHIDEventFieldDigitizerX, nx);
	collection->setFixedValue(kIOHIDEventFieldDigitizerY, ny);
	collection->setIntegerValue(kIOHIDEventFieldDigitizerRange, any);
	collection->setIntegerValue(kIOHIDEventFieldDigitizerTouch, any);
	collection->setIntegerValue(kIOHIDEventFieldDigitizerEventMask, cmask);
	collection->setIntegerValue(kIOHIDEventFieldDigitizerButtonMask, any ? 1 : 0);
	IOLockUnlock(fLock);

	/* Per-touch lines flood the screen console: boot-arg sweethidlog=1 */
	static int touch_log = -1;
	if (touch_log < 0) {
		int on = 0;
		PE_parse_boot_argn("sweethidlog", &on, sizeof(on));
		touch_log = on ? 1 : 0;
	}
	if (touch_log && was != down) {
		IOLog("SWEET HID: touch %d %s at %d,%d%s\n", finger, down ? "down" : "up", x, y,
		    fEdge[finger] ? " edge" : "");
	}
	dispatchEvent(collection);
	collection->release();
}

/* key: 0 power (side button), 1 volume up, 2 volume down, 3 home */
extern "C" void
sweet_hid_key(int key, int down)
{
	static const UInt32 usages[] = {
		kHIDUsage_Csmr_Power, kHIDUsage_Csmr_VolumeIncrement,
		kHIDUsage_Csmr_VolumeDecrement, kHIDUsage_Csmr_Menu,
	};

	if (key < 0 || key >= (int)(sizeof(usages) / sizeof(usages[0]))) {
		return;
	}
	if (!gSweetButtons) {
		IOLog("SWEET HID: key=%d %s dropped: SweetHIDButtons not started\n", key, down ? "down" : "up");
		return;
	}
	gSweetButtons->key(usages[key], down != 0);
	if (key == 0 && down) {
		sweet_fb_power_key_toggle();
	}
}

extern "C" void
sweet_hid_touch(int finger, int down, int x, int y)
{
	if (gSweetTouch) {
		gSweetTouch->touch(finger, down != 0, x, y);
	}
}
