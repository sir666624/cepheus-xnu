# CHANGELOG

## 0280 结论（固化）
- SweetHIDButtons 改为真实 `IOHIDDevice`（`HIDDefaultBehavior=true`）+ 显式 `IOHIDInterface`/`IOHIDEventDriver` 层级，由 event driver 解析 report 2。
- `IOHIDEventDriver` 已解析 report id=2，派发 key page=0xc usage 0xe9/0xea/0x30，1 clients，无 panic。
- 但 down/up 都是 `phase=0`；亮屏下仍无音量条、电源键不立即熄屏。
- 之前 t=644 后释放行缺失、后续按键无反应，状态机可能卡住；后续 0281 仅针对释放/状态机做异步 80ms 强制 release 修复，结果待测。
