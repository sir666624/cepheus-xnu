# HANDOFF（新对话只读本文件即可接手，2026-12-18 固化）

## 开机流程 / 关系 / 速度因素（FLOW-DOC-01，2026-12-20 固化）
1. 分工与耦合：boot 管内核/UEFI/DarwinBoot/payload/参数；userdata 管 SHNGROOT/HFSX 根/用户态/LaunchDaemons/swap；耦合点=`sweet_ufs` 解析 SHNGROOT + `rd=ufsroot1`。
2. 六阶段：Fastboot → DarwinBoot（512MiB owned window @ `0xC1004000`）→ XNU 早期（0264/sweetamp=1/cpufreq）→ `sweet_ufs`+SHNGROOT 挂根 → launchd/用户态 → backboardd/SpringBoard GUI。
3. 速度因素：`sweetamp=1`/A75 调度、cpufreq（A55/A75 频率与负载）、`sweetgpu`、日志刷屏（`-v`/bootlog）、swap/内存压力、userdata 是否 golden、VirtualAudio/audiomxd 回归、HFSX 完整性。
4. 固化约束：golden userdata=`out/cepheus/final/fastkey/userdata-root-ios18-golden.simg`（SHA256 短 `0750e9ca5171`，不改动）；禁止 p1key08/p1key12；无日志静默版停在早期 `SWEET EARLY 20`+89% 条是早期控制台末帧，不得盲判卡死。

## fixbootlog0282 实测（2026-12-20：仅黑屏+Home Indicator，不是桌面成功）
- boot：`out/cepheus/final/fixbootlog0282/boot-cepheus-fixbootlog0282.img`，SHA256 `2a0165effbae96a0e90abb8264f2e1a57fb33ebf124d17c5a98cc3b191cde32c`（短 `2a0165effbae`）；= diag0282 boot + 仅恢复正常 `_sweet_bootlog_stop` 首指令（`mov w8,#1`，fast0282 内核 `408254ed7343e1bb`），args 保留 `-v`/`launchd_log_serial=0`/`sweetfb_noconsole=0`。
- userdata：golden `out/cepheus/final/fastkey/userdata-root-ios18-golden.simg`，短 SHA `0750e9ca5171`（未改动）。
- 启动：2026-12-20 07:29:48.691 `fastboot boot`（4404mV，`BOOT_EXIT=0`）；约 t≈406s GUI present，t≈529s 起至整晚仅黑屏+底部居中白色 Home Indicator，无主屏图标。diag0282nov 同样整晚停在此状态。结论：bootlog stop 修复只去掉日志盖屏；`flags 0x3f`/swap/状态栏/Home Indicator 不等于主屏成功，缺 `0x40` SpringBoard 阶段。

## 基线 / 约束
- fast-golden boot：`out/cepheus/final/fast-golden/boot-cepheus-fast-golden-0273amp1.img`
  SHA256 `26a45d57492a0a768802472a066053329679c9faff143a064baf18dbe0419cdb`
- fast-golden kernel：`kernel.macho.fast-golden-0273amp1` SHA256 `ff94f5beb822977387ac56edc6c3e468a17b9ab8ffd313c170d15e44d081ea80`
- fast-golden userdata：`out/cepheus/final/fastkey/userdata-root-ios18-golden.simg`
  SHA256 `0750e9ca5171504373ce0b39516a9c288d7a801ec86d35a8eb558d58f83423a6`（20,113,166,336 B sparse）
- cmdline 关键：`sweetearlyfb=1` 偏移 12；`sweetamp=1 sweetgpu=0 sweettouch=0 sweetkeys=1 sweethidtest=5 sweetusb=0 sweetsample=- ufsstatssecs=0 sweetfb_noconsole=1 launchd_log_serial=1`，无 `-v`；基线启动≈6m40s。
- 禁止 fastboot flash/erase/format/改分区/改 fast-golden；失败只 `fastboot boot` 回退（`scripts/rollback_golden.sh`）；每次只改一个变量并先写 `STAGE-GATE.md`。

## 手机当前状态（2026-12-20 09:10 更新）
- **HFS 运行时损坏已抓到（09:09 0284probe 照片，t≈199–205s）**：屏幕持续刷 `SWEET HFSINC .../sweet_hfs/core/hfs_cnode.c:946 pid 117 reason 0` + `hfs_mark_inconsistent: Runtime corruption detected on t0 SROOT, fsck will be forced on next mount.`。这是 `hfs_getnewvnode` 的 catalog fork blocks/size 校验失败；pid 117 反复重试。后续照片（t≈348–357s）HFSINC 仍在刷，且 t=352 `CRASH ShortcutsTopHits sig 9 ... reason ns 7 code 0x3: extension check-in timeout`（看门狗超时 SIGKILL），为坏卷导致的次生用户态故障。golden raw `ios18-root-full-fixed.img` 的 `fsck.hfsplus -n` 为 OK，0274–0283 未改 HFS 驱动 → 损坏为设备运行期写入后产生（很可能 12-19 18:24 对 18:06 冷启动首启强制重启导致非日志 HFSX 目录损坏）。
- 当前运行：2026-12-20 09:05:45 `fastboot boot out/cepheus/final/0284probe/boot-cepheus-0284probe.img`（SHA `8712f3cf…db9c`，电池 4390mV，`BOOT_EXIT=0`，日志 `C:\Users\Administrator\AppData\Local\Temp\opencode\0284probe-boot.log`）；设备无 fastboot/adb。
- **修复已执行（2026-12-20 09:19–09:33）**：09:19:57→09:32:44 只刷 golden userdata（305/305 sparse OKAY，611 OKAY，0 FAILED，`FLASH_EXIT=0`，766.724s，日志 `C:\Users\Administrator\AppData\Local\Temp\opencode\flash-golden-fix-20261220.log`，golden SHA 复核 `0750e9ca5171…` 未变）；09:33:10.685 `fastboot boot fast-golden 0273amp1`（boot SHA `26a45d57…`，电池 4389mV，`BOOT_EXIT=0`，日志 `C:\Users\Administrator\AppData\Local\Temp\opencode\fastgolden-fix-20261220-boot.log`）。**10:17（约 44 分钟）仍停在早期控制台末帧（UniXNU 菜单 + SWEET EARLY 20 + 静态进度条），无 GUI**；用户反馈“单核跑”。44 分钟已超过成功基线 399s 与历史慢成功 34min，不正常；下一步需重启进 fastboot 后 boot 诊断镜像（diag/0284probe）判断 HFSINC 是否复发、A75 是否空闲、卡在哪个阶段；若继续盲等上限 60 分钟（约 10:33）。
- 2026-12-20 10:19:28.393 已重启进 fastboot 并 `fastboot boot out/cepheus/final/0284probe/boot-cepheus-0284probe.img`（SHA `8712f3cf…db9c`，电池 4385mV，`BOOT_EXIT=0`，日志 `C:\Users\Administrator\AppData\Local\Temp\opencode\0284probe-boot-after-reflash.log`）。
- 10:24 探针照片（t≈317s）：重刷 golden 后**无 HFSINC/CRASH**；`SMP` 显示 SpringBoard 线程 t36–t53 活跃（t=279）；心跳 `t=279 a75=2419M/100%`、`t=309 a55=768M/31% a75=710M/77% st=springboard+71s` → 非单核，SpringBoard 已启动。
- 10:30 探针照片（t≈609s）：仍无 HFSINC/CRASH；顶部出现 iOS 状态栏（4:03/电量100）→ GUI 已 present；`SMP SpringBoard` t39–t55 活跃（t=519，线程 pc 变化、新线程出现）；心跳 t=519–609 两簇 56–100% 忙，`st=springboard+281..371s`。verbose 覆盖主屏，下一步切静默 `fast0283` 验证实际桌面。
- 2026-12-20 10:37:05.871 已 `fastboot boot out/cepheus/final/fast0283/boot-cepheus-fast0283.img`（boot SHA `f3d1fc08…040f`，电池 4403mV，`BOOT_EXIT=0`，日志 `C:\Users\Administrator\AppData\Local\Temp\opencode\fast0283-after-golden-fix-boot.log`）。
- **2026-12-20 10:43 用户确认“已经入桌面”**：约 6.6 分钟（≈400s）进主屏，修复成功。根因=12-19 强杀导致非日志 HFSX 运行时损坏；重刷 golden（09:19–09:32）后 0284probe 无 HFSINC、A75 活跃、SpringBoard/GUI present，静默 fast0283 成功进桌面。当前可用组合：`fast0283` + 干净 golden userdata。
- **2026-12-20 10:45 用户确认电源键正常**；代码/文档已推送 GitHub `sir666624/cepheus-xnu` 分支 `cepheus-ios18`（commit `65fd2840`）；备份在 `D:\mi9-backups\cepheus-ios18-20261220\`（含 README/SHA256SUMS/完整 bundle/证据）；E: 与 WSL 已清理（E: 可用 229.7 GB，`ext4.vhdx` 184.05→50.67 GB）。详见 `STATE.md` 末节。
- 之前 fast-golden 0273amp1 基线复验结果：08:46:33 启动，08:55 仅黑屏+Home Indicator；boot/kernel SHA 与 12-17 成功基线完全一致，结合本次 HFSINC 证据，当时设备卷已处于损坏状态，不是 boot 问题。
- 12-19 userdata 刷写 7 次：p1key08（00:25:43）、p1key12（09:33:55）、p1key08（11:30:00/12:41:50/13:16:30）、golden（16:17:37→16:30:29、17:53:24→18:06:06，均 305/305 OK、FLASH_EXIT=0）；18:06 后无刷写。
- 电量：fastboot 报告 4390mV；iOS 显示 1%（假读数，一直插电）。
- 真实触摸 = cepheus ST-FTS（I2C 0x49/SE17 0xc80000/IRQ GPIO122/reset GPIO12）；`sweettouch=0` 合成上滑后备保留。

## 当前卡点（0282/0283 主屏不出现）
- 0282/0283 已到 launchd/backboardd/GUI/HID（`flags 0x3f`，swap 1–4，diag0283 状态栏时间/电量可见、电源键可切 display off/on），但主屏图标始终不出现；fast 静默版只见黑屏+Home Indicator，diag0282nov 整晚同样，不是桌面。
- 0273amp1 -> 0283 的增量主要是 0280 HID 重写（SweetHIDButtons 改为 IOHIDDevice/IOHIDInterface/IOHIDEventDriver）、0281 异步 80ms 释放、0282 phase、0283 power key；Framebuffer 仅 0283 加 power toggle/requestPowerChange 封装。
- **纠正**：注入器 `+0x150` 不是 `initIterator`。OSArray 对象 vptr 指向 `__ZTV7OSArray+0x10`；`+0x150` 是 `OSArray::getCount()`，client 检查正常无破坏，勿改为 `+0x160`（`getCapacityIncrement`）。
- diag0283 心跳 t≈3071 后 A75 多 0%/710M、A55 50-60%，而 fast-golden 成功时 A75 68-83%，提示 SpringBoard 可能挂在/死在用户态；需开启 crash/sampler 诊断。
- 已备快速探针 `out/cepheus/final/0284probe/boot-cepheus-0284probe.img`（SHA256 `8712f3cf9a2c72f1140a3ff09dc0d58567f410f61e6eb7263a2d93c323d6db9c`，内核 `6ed0436c2136191e...`）：0283-diag + 恢复 `CRASH` 输出 + `sweetsample=SpringBoard,backboardd` + `sweetscan=backboardd,SpringBoard`，bootlog 保持不停止便于拍照读日志。

## 已构建产物
- diag0280：boot `3eb69728f8272d7e8bfdcac0a6b21b6b1ac2b1d233a7b462973be60c42e85a2e`；kernel `12e7c8c29d01c2a9caff05485ebf5b603fb66b4879cbde706dd798ee4592bab5`；CI `50205754027` success。
- diag0281：boot `bbf05e4c50d9ce51069a1dfe74d530d5dcb529ab056a4aee50bdce36f7ba8cf1`；kernel `272b8deaa1820ee89a23c5881cdde87475aed289c982290ca65054490de4e188`；CI `50213679192` success；`out/cepheus/final/diag0281/`。
- fast0281：boot `da39878e528e0f6dcc5813dc4e1cfd02d631214845fc27097e0f9677f394ab95`；kernel `6d503821eec8eb7933b4d0b4bb43dc57beb24042224d624953c80ec13da82951`；静默 UI 备用。
- 0281 唯一改动：SweetHIDButtons 异步释放/状态机（`key()` 非阻塞；workloop `reportFired` 1ms 发 down、满 80ms 强制 `{2,0x0}` release 并复位 bitmask/fReported）；其余 0280 参数未改。

## 下一步（唯一任务，见 NEXT_TASK.md）
- 验证 diag0281：进桌面保持点亮，依次单独短按音量加、音量减、电源键；确认每次按键均有 down 与约 80ms 后 `bits=0x0` release、后续 `SWEET KEYS` 持续不卡死；记录 UI（音量条/电源熄屏亮屏）。
- 若 release/状态机正常但 UI 仍无反应：停止，等待确认后仅做 phase 单变量（down=1/up=4），不动 Usage Pair/Descriptor/HIDDefaultBehavior/backboardd/触摸。
- 若 UI 正常：记录成功；后续才评估 fast0281 静默复验。

## 文件
- `STATE.md`：基线/手机状态/卡点；`NEXT_TASK.md`：仅当前任务；`STAGE-GATE.md`：P1 未通过证据/原因；`CHANGELOG.md`：0280 结论。
- 关键源码：`work/src-0281/SweetHID.cpp`（0280 基线 `work/src-0280/SweetHID.cpp`）；补丁：`repos/UniXNU-cepheus1/xnu/patches-11215/0280-sweet-hid-iohiddevice-driver.patch`、`0281-sweet-hid-buttons-async-release.patch`。
- 脚本：`scripts/check_golden.sh`、`scripts/rollback_golden.sh`、`scripts/summarize_log.py`；构建脚本 `work/scripts/`（0281 系列）；注意 `work/scripts/upload-0273.sh` 的 GitHub token 已移除。
