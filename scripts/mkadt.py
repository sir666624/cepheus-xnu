#!/usr/bin/env python3
"""Build the minimal Apple Device Tree that the SWEET xnu needs to boot.

Only what the early boot path actually reads (see NOTES.md); every MMIO
address comes from the device's live FDT (see tools/devices.py for the
per-board profile).

Usage:  mkadt.py OUT.adt [--device sweet|guacamole|cepheus] [--dump] [--qemu] [--highmem]
"""
import hashlib, os, struct, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import adt      # noqa: E402
import devices  # noqa: E402

# /arm-io children are relative to this; it must not be 0 (serial_init bails)
SOC_BASE = 0x01000000

SWEET_ECID = 0x5357454554000001  # 'SWEET' + 1, synthetic

# ios-sweet's SweetCPU driver (xnu/patches/0018) matches IONameMatch
# 'qcom,kryo470' because sweet is a Snapdragon 732G. The kernel we build is
# the same SWEET build for every board, so every board's ADT has to carry that
# string on its cpu nodes or the CPU driver never loads.
SWEET_CPU_MATCH = 'qcom,kryo470'
# QEMU virt (-M virt,gic-version=3 -cpu cortex-a76): GICD/GICR and the generic timer's CNTFRQ
QEMU_GICD, QEMU_GICR, QEMU_TIMEBASE = 0x08000000, 0x080a0000, 62500000
QEMU_VTIMER_INTID = 27

BOOT_MANIFEST_HASH = hashlib.sha384(b'sweet boot manifest').digest()

# The iOS userland is the iPhone X (iPhone10,3 / D22AP) IPSW. MobileGestalt
# derives product type, device class, home-button-less UI, artwork etc. from
# the root identity and /product of the real D22AP device tree. That tree is
# an Apple artifact (kept out of git): extract it from the IPSW with
#   tools/remotezip.py URL DeviceTree.d22ap.im4p DIR
#   ipsw img4 im4p extract DIR/Firmware/all_flash/DeviceTree.d22ap.im4p -o d22ap.adt
D22AP_ADT = os.environ.get('UNIXNU_D22AP_ADT', os.path.join(os.path.dirname(os.path.abspath(__file__)), 'base-d22ap.adt'))


def d22ap_product(path=D22AP_ADT):
    """/product properties of the real D22AP tree, without the syscfg
    placeholders iBoot would fill in (flag bit set) and the node bookkeeping."""
    if not os.path.exists(path):
        print(f'warning: {path} missing, no /product node', file=sys.stderr)
        return None
    root, _ = adt.parse(open(path, 'rb').read())
    for c in root.children:
        if dict((k, v) for k, f, v in c.props).get('name') == b'product\0':
            return [(k, v) for k, f, v in c.props if not f and k not in ('name', 'AAPL,phandle')]
    raise SystemExit(f'{path}: no /product node')

u32 = lambda *v: struct.pack('<%dI' % len(v), *v)
u64 = lambda *v: struct.pack('<%dQ' % len(v), *v)
cstr = lambda s: s.encode() + b'\0'


def build_stamp():
    """A short string the kernel prints on screen as "iBoot version: <stamp>".

    The kernel reads /chosen/firmware-version and prints it verbatim, so this
    is how a photo of the screen says which build is running. A fixed value
    ("sweet-shim") made two different images look identical on the panel.
    """
    explicit = os.environ.get('CEPHEUS_BUILD_STAMP')
    if explicit:
        return explicit
    return 'sweet-shim'


def node(name, props=(), children=()):
    n = adt.Node()
    n.props = [('name', 0, cstr(name))] + [(k, 0, v) for k, v in props]
    n.children = list(children)
    return n


def build(seed=None, qemu=False, highmem=False, device='sweet', dram_size=None, owned_memory_size=None,
          wifi_mac=None, canvas_w=1125, canvas_h=2436, display_scale=3):
    """qemu=True: same tree, but with QEMU virt's GIC addresses and CNTFRQ (tools/qemu-sweet.py).
    dram_size overrides the profile's kernel RAM size (e.g. 0x180000000 on an 8 GB guacamole).
    owned_memory_size emits /chosen/darwinboot-memory-size for the contiguous kernel window.
    wifi_mac optionally emits /chosen/mac-address-wifi0 (6-byte locally administered unicast MAC).
    canvas_w/canvas_h/display_scale select the CoreAnimation render target; 750x1624@2x is
    the same 375x812-point iPhone X layout with 2.25x fewer pixels than 1125x2436@3x."""
    if owned_memory_size is not None and (
            not 0x10000000 <= owned_memory_size <= 0x200000000 or owned_memory_size & 0x1FFFFF):
        raise SystemExit('owned-memory-size must be 256 MiB..8 GiB in 2 MiB steps')
    wifi_mac_bytes = None
    if wifi_mac is not None:
        if isinstance(wifi_mac, (bytes, bytearray)):
            wifi_mac_bytes = bytes(wifi_mac)
        else:
            parts = str(wifi_mac).split(':')
            if len(parts) != 6 or any(len(p) != 2 for p in parts):
                raise SystemExit('wifi-addr must be 6 hex bytes like 02:11:22:33:44:55')
            try:
                wifi_mac_bytes = bytes(int(p, 16) for p in parts)
            except ValueError:
                raise SystemExit(f'invalid wifi-addr: {wifi_mac}')
        if len(wifi_mac_bytes) != 6 or (wifi_mac_bytes[0] & 0x03) != 0x02:
            raise SystemExit(f'wifi-addr must be a locally administered unicast MAC (02:..): {wifi_mac}')
    dev = devices.get(device)
    phys_base, mem_size = (dev['high_phys_base'], dev['high_mem_size']) if highmem else (dev['phys_base'], dev['mem_size'])
    if dram_size is not None:
        mem_size = dram_size
    gicd, gicr, timebase = (QEMU_GICD, QEMU_GICR, QEMU_TIMEBASE) if qemu else (dev['gicd'], dev['gicr'], dev['timebase'])
    fb, fb_size = dev['fb'], dev['fb_size']
    gicd_size, gicr_size = dev['gicd_size'], dev['gicr_size']
    ufs, ufs_size = dev['ufs'], dev['ufs_size']
    vtimer_intid = QEMU_VTIMER_INTID if qemu else dev['vtimer_intid']
    seed = seed if seed is not None else os.urandom(64)
    phandle = iter(range(1, 1000))
    ph = lambda: ('AAPL,phandle', u32(next(phandle)))

    chosen = node('chosen', [
        ph(),
        ('dram-base', u64(phys_base)),
        ('dram-size', u64(mem_size)),
        *([('darwinboot-memory-size', u64(owned_memory_size))] if owned_memory_size else []),
        ('random-seed', seed),
        ('debug-enabled', u32(1)),
        # XNU prints this verbatim as "iBoot version: <value>" from
        # pexpert/arm/pe_init.c, so the build stamp is what tells you on the
        # SCREEN which image is actually running. Override with
        #   CEPHEUS_BUILD_STAMP="something" scripts/build-payload.py
        ('firmware-version', cstr(build_stamp())),
        ('system-firmware-version', cstr(build_stamp())),
        # iBoot's SHA-384 of the boot manifest; /sbin/mount -P 1 exits unless
        # it exists (bind mounts /private/preboot/<hex>/usr/standalone/firmware,
        # tolerating a missing directory). Fixed stand-in value.
        ('boot-manifest-hash', BOOT_MANIFEST_HASH),
        # libimg4 (cryptexd) aborts "failed to get crypto algorithm" without
        # it; real A11+ device trees say sha2-384.
        ('crypto-hash-method', cstr('sha2-384')),
        # MobileGestalt's screen class: display-scale (u32, default 0) comes
        # from /chosen, the pixel size from IOMobileFramebuffer. Scale 0 makes
        # SpringBoard's FBSDisplayMode "infxinf@0x" invalid. 1080x2400 @3x =
        # 360x800 points (like iPhone X class devices).
        ('display-scale', u32(display_scale)),
        # XNU derives IOPlatformUUID (gethostuuid) from these on arm; without
        # them CFPreferences cannot use kCFPreferencesCurrentHost (no ByHost
        # files), so e.g. DataMigration never records LastSystemVersion and
        # migrates on every boot. Synthetic ECID (not the phone's); chip-id
        # of the A11 that the iPhone X userland expects.
        ('unique-chip-id', struct.pack('<Q', SWEET_ECID)),
        ('chip-id', u32(0x8015)),
        # Security status as on a dev-fused, undemoted board (tuple 0,0,1,1):
        # MobileGestalt reads these from /chosen, and mobileactivationd's
        # DeviceType then takes its native "Hactivation" branch (state
        # Activated without an activation record; no SEP, no baseband here).
        ('certificate-production-status', u32(0)),
        ('effective-production-status-ap', u32(0)),
        ('certificate-security-mode', u32(1)),
        ('effective-security-mode-sep', u32(1)),
        # Optional isolation-test property: MobileGestalt's Wi-Fi address.
        # Without it MobileGestalt waits for an IONetworkController (there is
        # no Wi-Fi driver) and lsd's first-boot LaunchServices seed stalls.
        *([('mac-address-wifi0', wifi_mac_bytes)] if wifi_mac_bytes else []),
    ], [node('memory-map', [ph()]),
        # Local boot policy (kern_csr.c): SIP relaxed like `csrutil disable`
        # (lp-sip0: untrusted kexts, unrestricted FS, task_for_pid, kernel
        # debugger, dtrace, nvram), lp-sip1: unauthenticated (unsealed) root.
        node('asmb', [ph(), ('lp-sip0', u64(0x6f)), ('lp-sip1', u32(1))])])

    # SWEET SMP: all cores in physical-core order as one homogeneous cluster
    # (sweet: 0-5 A55 + 6-7 A76; guacamole/cepheus: 0-3 A55 + 4-7 A76). The
    # kernel defaults to one and uses cpus=N to select an initial prefix.
    cpu_nodes = []
    for core in range(1 if qemu else dev['cpus']):
        cpu_nodes.append(node(f'cpu{core}', [
            ph(),
            ('device_type', cstr('cpu')),
            # SweetCPU's personality (ios-sweet 0018) is
            #   'IOClass' = SweetCPU; 'IOProviderClass' = IOPlatformDevice;
            #   'IONameMatch' = 'qcom,kryo470';
            # and IODTCompareNubName() matches on name, compatible,
            # device_type and model. cepheus is Kryo 485, so with only
            # 'qcom,kryo485' the driver never instantiates, IOCPU::
            # initCPUInterruptController() never runs, ml_set_max_cpus() is
            # never called, and kperf_init_early()'s ml_wait_max_cpus() sleeps
            # forever -- the boot stops with no panic and no further output.
            # Keep the real SoC name first and add the match string the
            # built kernel looks for.
            ('compatible', cstr(dev['cpu_compat']) + cstr(SWEET_CPU_MATCH)
                + cstr('ARM,v8')),
            ('reg', u32(dev['cpu_regs'][core])),  # actual MPIDR Aff1:Aff0, NOT logical ID
            ('cpu-id', u32(core)),   # descriptive: XNU assigns IDs by DT order
            ('cluster-id', u32(0)),  # descriptive; see ml_parse_cpu_topology
            ('cluster-type', u32(0)),  # homogeneous CLUSTER_TYPE_SMP, not AMP
            ('die-cluster-id', u32(0)),
            ('cluster-core-id', u32(core)),
            ('l2-cache-id', u32(core)),  # distinct per-core L2 nodes in live FDT
            ('l3-cache-id', u32(0)),     # shared L3
            ('state', cstr('running' if core == 0 else 'stopped')),
            ('timebase-frequency', u32(timebase)),
            ('clock-frequency', u32(dev['cpu_clocks'][core])),
            ('bus-frequency', u32(dev['bus_frequency'])),
            ('memory-frequency', u32(dev['memory_frequency'])),
            ('peripheral-frequency', u32(timebase)),
            ('fixed-frequency', u32(timebase)),
        ]))
    cpus = node('cpus', [ph(), ('#address-cells', u32(1)),
                         ('#size-cells', u32(0))], cpu_nodes)

    gic = node('gic', [
        ph(),
        ('compatible', cstr('arm,gic-v3')),
        ('interrupt-controller', b''),
        ('virtual-timer-intid', u32(vtimer_intid)),
        ('reg', u64(gicd - SOC_BASE, gicd_size, gicr - SOC_BASE, gicr_size)),
    ])
    arm_io = node('arm-io', [
        ph(),
        ('device_type', cstr('sweet-io')),
        ('compatible', cstr('sweet-io') + cstr('arm-io')),
        ('#address-cells', u32(2)),
        ('#size-cells', u32(2)),
        ('ranges', u64(0, SOC_BASE, 0x100000000 - SOC_BASE)),
    ], [gic,
        # No hardware: watchdogd checks IODeviceTree:/arm-io/wdt for no-pmu and
        # otherwise crashes trying to set the PMU boot stage (customer builds
        # ignore the -wdt_no_pmu boot-arg).
        node('wdt', [ph(), ('no-pmu', u32(1))]),
        # Main display: IOMobileFramebuffer.framework counts /arm-io children
        # with this device_type and reads the canvas size from the node
        # (the presented iPhone X size, see SweetFramebuffer.cpp);
        # the kernel's AppleCLCD matches the compatible string.
        node('disp0', [
            ph(),
            ('device_type', cstr('display-subsystem')),
            ('compatible', cstr('sweet,display')),
            ('canvas-width', u32(canvas_w)),
            ('canvas-height', u32(canvas_h)),
        ])])

    # The early pe_serial fbcon bypasses the VM allocator (it runs before
    # STARTUP_SUB_KMEM) and maps this node through pmap_map_bd().  On the
    # ARM_LARGE_MEMORY xnu-11215 build only the 32 MiB L1 block containing
    # dynamic_memory_begin is pre-mapped, so a full 36 MiB splash mapping
    # crosses into an empty L1 entry and panics.  Map only the top of the
    # splash for the early console; the real SweetFramebuffer uses
    # boot_args->Video for the full panel.
    #
    # CEPHESUS_NO_FBCON=1 omits the node entirely for isolation boots: no
    # early pmap_map_bd() mapping at all, while SweetFramebuffer still uses
    # boot_args->Video.
    fbcon = None
    if not os.environ.get('CEPHESUS_NO_FBCON'):
        fbcon_size = min(fb_size, dev.get('fbcon_size', fb_size))
        fbcon_height = dev['fb_h']
        if fbcon_size < fb_size:
            fbcon_height = max(32, min(fbcon_height, fbcon_size // dev['fb_stride']))
        fbcon = node('sweet-fbcon', [
            ph(),
            ('reg', u64(fb, fbcon_size)),
            ('width', u32(dev['fb_w'])),
            ('height', u32(fbcon_height)),
            ('stride', u32(dev['fb_stride'])),
        ])

    # bsd/dev/sweet_ufs.c: the UFS host ABL leaves running (absolute physical reg).
    ufs = node('sweet-ufs', [
        ph(),
        ('compatible', cstr('qcom,ufshc')),
        ('reg', u64(ufs, ufs_size)),
    ])

    # pmap_compute_max_asids requires the node even when no overrides are set.
    defaults = node('defaults', [ph(), ('no-effaceable-storage', u32(1))])

    # MobileGestalt HomeButtonType = IODeviceTree:/buttons home-button-type
    # (D22AP: 2, no Home button; absent = 0 = Home-button device).
    buttons = node('buttons', [
        ph(),
        ('button-names', cstr('volup') + cstr('voldown') + cstr('hold')),
        ('home-button-type', u32(2)),
        ('opposed-power-vol-buttons', u32(1)),
    ])

    product_props = d22ap_product()
    product = [node('product', [ph()] + product_props)] if product_props else []

    # Identity of the iPhone X whose userland runs here: compatible[0] is
    # hw.model/hw.target (D22AP), model is hw.machine/hw.product (iPhone10,3).
    #
    # The built-in SweetPlatformExpert personality is IONameMatch 'xiaomi,sweet'
    # and IODTCompareNubName compares that key against the root's
    # name/compatible/device_type/model, so every board built from the SWEET
    # machine config must carry that exact string in /compatible - otherwise no
    # IOPlatformExpert matches and IOPanicPlatform panics with "Unable to find
    # driver for this platform". `platform_match` in devices.py supplies it;
    # board/soc strings follow for identification and live-FDT audits.
    platform_match = dev.get('platform_match', 'xiaomi,sweet')
    return node('device-tree', [
        ph(),
        ('compatible', cstr('D22AP') + cstr('iPhone10,3') + cstr(platform_match) + cstr(dev['board_compat']) + cstr(dev['soc_compat']) + cstr('AppleARM')),
        ('model', cstr('iPhone10,3')),
        ('target-type', cstr('D22')),
        ('target-sub-type', cstr('D22AP')),
        ('manufacturer', cstr('Apple Inc.')),
        ('#address-cells', u32(2)),
        ('#size-cells', u32(2)),
    ], [chosen, defaults, cpus, arm_io] + ([fbcon] if fbcon is not None else []) + [buttons] + product + ([] if qemu else [ufs]))


if __name__ == '__main__':
    import argparse
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('out')
    ap.add_argument('--device', default='sweet', choices=sorted(devices.DEVICES),
                    help='hardware profile (tools/devices.py)')
    ap.add_argument('--qemu', action='store_true', help='QEMU virt GIC/CNTFRQ instead of the board')
    ap.add_argument('--highmem', action='store_true', help='kernel RAM from the upper DDR bank (phone default)')
    ap.add_argument('--dram-size', type=lambda s: int(s, 0), default=None,
                    help='override the kernel RAM size, e.g. 0x180000000 for an 8 GB guacamole')
    ap.add_argument('--owned-memory-size', type=lambda s: int(s, 0), default=None,
                    help='DarwinBoot contiguous window in bytes (256 MiB..8 GiB, 2 MiB steps)')
    ap.add_argument('--wifi-addr', default=None, metavar='02:xx:xx:xx:xx:xx',
                    help='optional /chosen/mac-address-wifi0 (locally administered unicast MAC)')
    ap.add_argument('--canvas', default=None, metavar='WxH',
                    help='CoreAnimation canvas, e.g. 750x1624 (default 1125x2436)')
    ap.add_argument('--display-scale', type=int, choices=(2, 3), default=3,
                    help='MobileGestalt display scale (2 or 3, default 3)')
    ap.add_argument('--dump', action='store_true')
    args = ap.parse_args()
    if args.dump and os.path.exists(args.out):
        blob = open(args.out, 'rb').read()
        adt.dump(adt.parse(blob)[0])
        print(f'{args.out}: {len(blob)} bytes (existing file, not rebuilt)', file=sys.stderr)
        sys.exit(0)
    canvas_w, canvas_h = 1125, 2436
    if args.canvas:
        try:
            canvas_w, canvas_h = (int(v, 0) for v in args.canvas.lower().split('x'))
        except ValueError:
            raise SystemExit(f'invalid --canvas {args.canvas!r}; expected WxH, e.g. 750x1624')
    root = build(qemu=args.qemu, highmem=args.highmem, device=args.device,
                 dram_size=args.dram_size, owned_memory_size=args.owned_memory_size,
                 wifi_mac=args.wifi_addr, canvas_w=canvas_w, canvas_h=canvas_h,
                 display_scale=args.display_scale)
    blob = adt.serialize(root)
    open(args.out, 'wb').write(blob)
    if args.dump:
        adt.dump(adt.parse(blob)[0])
    print(f'{args.out}: {len(blob)} bytes ({args.device})', file=sys.stderr)
