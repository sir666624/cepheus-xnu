# STAGE-GATE

## 2026-12-20 09:09 HFS 运行时损坏（0284probe 屏幕照片）
- 状态：**根因指向 HFSX 目录损坏**（非 boot；golden 镜像本身 fsck 干净）
- 证据：t≈199–205s 屏幕持续刷 `SWEET HFSINC .../sweet_hfs/core/hfs_cnode.c:946 pid 117 reason 0` 与 `hfs_mark_inconsistent: Runtime corruption detected on t0 SROOT, fsck will be forced on next mount.`；t≈348–357s 仍在刷，t=352 `CRASH ShortcutsTopHits sig 9 ... reason ns 7 code 0x3: extension check-in timeout`（次生看门狗超时退出）
- 代码：`hfs_cnode.c:946` 在 `hfs_getnewvnode` 中 `vtype != VDIR && forkp && (attrp->ca_blocks < forkp->cf_blocks || howmany(cf_size, blockSize) > cf_blocks || ...)` 失败；`hfs_mark_inconsistent` 只打印/置卷 inconsistent 位，不修复。
- 对照：`fsck.hfsplus -n ios18-root-full-fixed.img` → `The volume iOSRoot appears to be OK`，非日志卷；0274–0283 未改 sweet_hfs。
- 推测：12-19 18:06 重刷 golden 后冷启动首启写入 `/private/var`，18:24 被强制重启（长按电源），非日志 HFSX 未卸载导致目录损坏；之后所有启动（含 08:46 fast-golden 与 09:05 0284probe）都在损坏卷上运行。
- 修复执行（2026-12-20 09:19–09:33）：只重刷 golden userdata（305/305 sparse OKAY，0 FAILED，`FLASH_EXIT=0`，766.724s）→ 09:33:10.685 `fastboot boot fast-golden 0273amp1`（`BOOT_EXIT=0`）；冷启动首启不按键/不断电。
- 2026-12-20 10:17（启动后约 44 分钟）：仍停在 UniXNU 菜单 + `SWEET EARLY 20` 早期帧，无 GUI；**未通过**（超过 30 分钟门限），需诊断重启后 HFSINC 是否复发/是否单核/卡在哪个阶段。
- 2026-12-20 10:19:28 重启 `0284probe`（SHA `8712f3cf…db9c`）；t≈317s 照片：无 HFSINC/CRASH；SpringBoard 线程采样活跃（t=279）；心跳 t=279 `a75=2419M/100%`、t=309 `a55=768M/31% a75=710M/77% st=springboard+71s`，非单核，SpringBoard 已启动。
- 10:30 照片（t≈609s）：无 HFSINC/CRASH；顶部 iOS 状态栏（4:03/100）出现 → GUI 已 present；SpringBoard 线程 t39–t55 活跃（t=519）；心跳 t=519–609 两簇 56–100%，`st=springboard+281..371s`。verbose 盖住主屏，下一步切静默 `fast0283` 验证桌面。
- 2026-12-20 10:37:05.871 启动静默版 `fast0283`（boot SHA `f3d1fc08…`，`BOOT_EXIT=0`，电池 4403mV）；**10:43 用户确认已进桌面（约 6.6 分钟 / ≈400s）— 通过主屏门限，HFSX 损坏修复成功**。推荐组合：`fast0283` + 干净 golden userdata。
- 2026-12-20 10:45 用户确认电源键正常；代码/文档已推送 `sir666624/cepheus-xnu` 分支 `cepheus-ios18`（commit `65fd2840`）；备份 `D:\mi9-backups\cepheus-ios18-20261220\`；E: 与 WSL 已清理（`ext4.vhdx` 50.67 GB）。

## 2026-12-20 fast-golden 0273amp1 基线复验
- 状态：**未通过主屏门限**（08:46:33 启动，08:55 确认仅黑屏+底部白色 Home Indicator；boot/kernel SHA 与 12-17 成功基线一致）
- 证据：日志 `C:\Users\Administrator\AppData\Local\Temp\opencode\fastgolden-verify-boot.log`（`BOOT_EXIT=0`）；boot SHA `26a45d57...`、kernel SHA `ff94f5be...` 未变；golden userdata 文件 SHA `0750e9ca5171` 未变
- 12-19 userdata 刷写：p1key08/p1key12 共 5 次（00:25–13:16），golden 重刷 2 次（16:17→16:30、17:53→18:06，均 305/305 OK）；18:06 后无刷写
- 初步判断：boot 非变量；重刷 golden 清空了运行期 `/private/var` 状态（golden raw 仅 46 个文件），可能与此有关；需用 0284probe 开启 crash/sampler 判断 SpringBoard 是崩溃/卡住/无数据

## 0283 golden 启动（2026-12-19，仅到 GUI/HID，不是桌面成功）
- 状态：**未通过主屏门限**（`flags 0x3f`、swap、状态栏/电源键正常；缺 `0x40`，主屏图标不可见）
- boot：`out/cepheus/final/diag0283/boot-cepheus-diag0283.img`，SHA256 `c1c4f8733e47c19d97725f0fbb77199e7921e376494df6b57924510b3cb12b4b`（短 `c1c4f8733e47`）
- userdata：`out/cepheus/final/fastkey/userdata-root-ios18-golden.simg`，SHA256 `0750e9ca5171504373ce0b39516a9c288d7a801ec86d35a8eb558d58f83423a6`（短 `0750e9ca5171`，未改动）
- 启动：2026-12-19 22:15:49.752 `fastboot boot`，`BOOT_EXIT=0`
- 证据：
  - t=2596 `SWEET FB: display on`；t=2793 `SWEET STAGE: hid (flags 0x3f)`。
  - t=2793–2807 / t=3663 `SWEET FB: swap ... 1125x2436`（swap 1–4，backboardd 合成）。
  - t=3660 电源键 `SWEET FB: display off (screen black in one step)`；t=3663 再按 `SWEET FB: display on` + swap 4 surface 4 `1125x2436`。
  - 桌面 GUI 已合成（verbose 日志覆盖，状态栏 4:46/电量 1）。
- 观察项：t=3071 起心跳 `a55=300M/49–72% a75=710M/0%`；A75 空闲与主屏未渲染一致，需 crash/sampler 诊断。
- 2026-12-20 纠偏：fixbootlog0282 恢复 bootlog stop 后仅黑屏+底部 Home Indicator，整晚无主屏；diag0282nov 同样。`flags 0x3f`/Home Indicator 不等于桌面成功。

## 历史：P1 按键阶段（0280/0281，保留记录）
- 状态：**未通过**（阻塞，不得进入下一阶段）
- 证据：
  - 0280（CI `50205754027` success；diag0280 boot `3eb69728f8272d7e8bfdcac0a6b21b6b1ac2b1d233a7b462973be60c42e85a2e` / kernel `12e7c8c29d01c2a9caff05485ebf5b603fb66b4879cbde706dd798ee4592bab5`）：`IOHIDEventDriver` 已解析 report id=2，派发 key page=0xc usage 0xe9/0xea/0x30，1 clients，无 panic。
  - 0280 日志：down/up 都是 `phase=0`；亮屏桌面实测仍无音量条、电源键不立即熄屏。
  - 0280 状态机：t=644 按音量加只有 down/bits=0x4/phase=0，到 t=653 心跳未见 down=0 / up / bits=0x0 释放行，后续按键无反应（释放行缺失/状态机可能卡住）。
  - 0281（CI `50213679192` success；diag0281 boot `bbf05e4c50d9ce51069a1dfe74d530d5dcb529ab056a4aee50bdce36f7ba8cf1` / kernel `272b8deaa1820ee89a23c5881cdde87475aed289c982290ca65054490de4e188`）：已实现非阻塞异步 80ms 强制 release 并复位 bitmask；20:27:54 `fastboot boot` 成功（`6f787064`，exit=0），尚无用户测试结果。
- 未通过原因：
  1. 事件层 phase=0，亮屏音量条/电源熄灭 UI 未通过；
  2. 0280 的释放行缺失/后续按键无反应问题尚未经 0281 实测确认修复；
  3. 依门限不进入下一阶段，不叠加 phase 修改。
- 下一阶段准入条件：diag0281 三键每次按下后约 80ms 均有 `bits=0x0` release、后续 `SWEET KEYS` 持续；UI 结果记录后，再决定是否单独做 phase 单变量。
