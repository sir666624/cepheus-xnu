# STATE（2026-12-20 更新：fast-golden 基线在 golden 重刷后未复现，主屏仍未出现）

## 开机流程 / 关系 / 速度因素（FLOW-DOC-01，2026-12-20 固化）
1. 分工与耦合：boot 管内核/UEFI/DarwinBoot/payload/参数；userdata 管 SHNGROOT/HFSX 根/用户态/LaunchDaemons/swap；耦合点=`sweet_ufs` 解析 SHNGROOT + `rd=ufsroot1`。
2. 六阶段：Fastboot → DarwinBoot（512MiB owned window @ `0xC1004000`）→ XNU 早期（0264/sweetamp=1/cpufreq）→ `sweet_ufs`+SHNGROOT 挂根 → launchd/用户态 → backboardd/SpringBoard GUI。
3. 速度因素：`sweetamp=1`/A75 调度、cpufreq（A55/A75 频率与负载）、`sweetgpu`、日志刷屏（`-v`/bootlog）、swap/内存压力、userdata 是否 golden、VirtualAudio/audiomxd 回归、HFSX 完整性。
4. 固化约束：golden userdata=`out/cepheus/final/fastkey/userdata-root-ios18-golden.simg`（SHA256 短 `0750e9ca5171`，不改动）；禁止 p1key08/p1key12；无日志静默版停在早期 `SWEET EARLY 20`+89% 条是早期控制台末帧，不得盲判卡死。

## fast-golden 基线
- boot: `out/cepheus/final/fast-golden/boot-cepheus-fast-golden-0273amp1.img`
  SHA256: `26a45d57492a0a768802472a066053329679c9faff143a064baf18dbe0419cdb`
- kernel: `out/cepheus/final/fast-golden/kernel.macho.fast-golden-0273amp1`
  SHA256: `ff94f5beb822977387ac56edc6c3e468a17b9ab8ffd313c170d15e44d081ea80`
- userdata: `out/cepheus/final/fastkey/userdata-root-ios18-golden.simg`
  SHA256: `0750e9ca5171504373ce0b39516a9c288d7a801ec86d35a8eb558d58f83423a6`（20,113,166,336 B sparse）
- cmdline: `out/cepheus/final/fast-golden/cmdline.txt`（572 B，`sweetearlyfb=1` 偏移 12）
  `sweetamp=1 sweetgpu=0 sweettouch=0 sweetkeys=1 sweethidtest=5 sweetusb=0 sweetsample=- ufsstatssecs=0 sweetfb_noconsole=1 launchd_log_serial=1`（无 `-v`）
- 内存窗口：512 MiB owned @ `0xC1004000`；基线启动≈399s（6m40s）；关键变量 `sweetamp=1`。
- **2026-12-20 08:46 基线复验失败（未复现桌面）**：08:46:33.768 `fastboot boot` 本镜像（boot/kernel SHA 与 12-17 成功基线逐字节一致，日志 `C:\Users\Administrator\AppData\Local\Temp\opencode\fastgolden-verify-boot.log`，`BOOT_EXIT=0`）；08:55 用户确认仅黑屏+底部白色 Home Indicator，无主屏图标。boot/media 未变，怀疑点转向 userdata 运行期状态。
- **12-19 userdata 刷写历史（`fastboot -S 64M flash userdata`，仅 userdata 分区）**：
  - 00:25:43 p1key08（VirtualAudio.plugin 移回 HAL）
  - 09:33:55 p1key12（audiomxd RunAtLoad=true）
  - 11:30:00 / 12:41:50 / 13:16:30 p1key08（三次“回退”仍为 p1key08）
  - 16:17:37→16:30:29 golden 恢复 #1（305/305 OKAY，`FLASH_EXIT=0`）→16:30:29 boot fast0283（46 分钟未进桌面）
  - 17:53:24→18:06:06 golden 恢复 #2（305/305 OKAY，`FLASH_EXIT=0`）→18:06:06 boot fast0283（18 分钟未进桌面）
  - 18:06:06 之后无任何 userdata 刷写记录；golden simg 文件 SHA `0750e9ca5171` 未变。
- **成功记录（均在 p1key 刷写前，device userdata 已多轮 rw 启动写入运行期数据）**：12-17 18:52:41→≈18:59:20 fast-golden 0273amp1 约 399s 进桌面；12-18 23:55/12-19 00:03 fast0283+golden 约 8 分钟进桌面。
- **golden 镜像内容核查**：golden raw（`ios18-root-full-fixed.img`）的 `/private/var` 仅 46 个文件（无 SpringBoard/Caches/Application Support/containers 运行期数据，`com.apple.purplebuddy.plist` 已 SetupDone=True）；重刷 golden 会把这些运行期数据全部清空，与成功时的“已预热”userdata 状态不同。

## 0282 桌面可见性实验（2026-12-19/20）
- diag0282 + golden：2026-12-19 23:34:39 启动（boot `7fc95b466510`），t=406s `SWEET STAGE: hid (flags 0x3f)` + swap 1–3 `1125x2436`，GUI present；但 diag 内核 `_sweet_bootlog_stop` 为 no-op，`-v` 日志继续盖屏。
- diag0282nov：2026-12-20 00:05:18 启动（boot `a783d8f7f95d`，仅去 `-v`，`sweetfb_noconsole=0`）。
- fixbootlog0282（当前候选）：`out/cepheus/final/fixbootlog0282/boot-cepheus-fixbootlog0282.img` SHA256 `2a0165effbae96a0e90abb8264f2e1a57fb33ebf124d17c5a98cc3b191cde32c`；由 diag0282 boot 仅把 FAT 内 `kernel.macho` 的 `_sweet_bootlog_stop` 4 字节换为 fast0282 正常实现（内核 SHA `408254ed7343e1bb`），args/ADT 与 diag0282 完全一致（保留 `-v`、`launchd_log_serial=0`、`sweetfb_noconsole=0`）。预期 t≈406s GUI present 后日志停止并露出桌面。
- **fixbootlog0282 实测（2026-12-20，仅黑屏+Home Indicator，非桌面成功）**：07:29:48.691 `fastboot boot`（battery 4404mV，`BOOT_EXIT=0`，日志 `C:\Users\Administrator\AppData\Local\Temp\opencode\fixbootlog0282-boot.log`）；约 t≈406s GUI 首帧后 verbose 日志停止刷新，t≈529s 现场确认屏幕全黑 + 底部居中白色 Home Indicator（短胶囊），之后整晚无主屏图标。用户确认 diag0282nov（00:05 启动）同样整晚停在该黑屏+Home Indicator，不是桌面。修复 bootlog stop 只解决了日志盖屏，未解决 SpringBoard 主屏不显示。
- **0282/0283 状态结论**：`SWEET STAGE: hid (flags 0x3f)` + swap 1–4 = launchd/backboardd/GUI/HID 已到，**不等于主屏/桌面成功**；目前缺 `0x40` SpringBoard 阶段位。diag0283 照片中的状态栏/电量/Home Indicator 仅说明有 GUI 帧，主屏内容未出现。
- **注入器 client 检查复核（2026-12-20）**：此前“`+0x150` 调 `initIterator` 破坏 sender”结论有误。`__ZTV7OSArray` 符号地址 `0x...5378`，对象 vptr 指向 `__ZTV7OSArray+0x10`（构造器 `add x8,#0x388` 实证）；对象 vtable `+0x150` = `OSArray::getCount()`（`__ZTV7OSArray+0x160`），`+0x140` 才是 `initIterator`。0272/0273/0283 的注入器 client 检查是正常 `getCount()`，不存在该内存破坏；不能改成 `+0x160`（那是 `getCapacityIncrement`，会跳过滑动注入）。

## diag0283 golden 校验（2026-12-19，仅 GUI present/按键切换，不是桌面成功）
- 状态：**kernel/launchd/GUI/HID 启动到 0x3f，主屏未出现**。
- boot：`out/cepheus/final/diag0283/boot-cepheus-diag0283.img`（SHA256 `c1c4f8733e47c19d97725f0fbb77199e7921e376494df6b57924510b3cb12b4b`，短 `c1c4f8733e47`）。
- userdata：`out/cepheus/final/fastkey/userdata-root-ios18-golden.simg`（SHA256 短 `0750e9ca5171`，未改动）。
- 启动：2026-12-19 22:15:49.752 `fastboot boot` 成功（`BOOT_EXIT=0`，日志 `C:\Users\Administrator\AppData\Local\Temp\opencode\cpu-chg-01-boot.log`）。
- 证据（现场屏幕照片日志）：t=2596 `SWEET FB: display on`；t=2793–2807 `SWEET STAGE: hid (flags 0x3f)`、`SWEET FB: swap 1–4 ... 1125x2436`；t=3660 电源键 `SWEET KEYS: key=0 down=1` → `SWEET FB: display off (screen black in one step)`，t=3663 再按 `SWEET FB: display on` + swap 4 surface 4 `1125x2436`。GUI 已合成（verbose 日志盖屏，状态栏 4:46/电量 1）。
- 观察项：t=3071 起心跳出现 `a55=300M/49–72% a75=710M/0%`，GUI 已 present 且电源键正常，留待后续单独立项排查。

## 手机状态
- **2026-12-20 修复执行（09:19:57–09:33:10）**：
  - 09:19:57.319→09:32:44.156 `fastboot -S 64M flash userdata` 重刷 golden（SHA256 `0750e9ca5171504373ce0b39516a9c288d7a801ec86d35a8eb558d58f83423a6`，305/305 sparse OKAY，611 OKAY，0 FAILED，`FLASH_EXIT=0`，766.724s，日志 `C:\Users\Administrator\AppData\Local\Temp\opencode\flash-golden-fix-20261220.log`）。
  - 09:33:10.685 `fastboot boot` `out/cepheus/final/fast-golden/boot-cepheus-fast-golden-0273amp1.img`（boot SHA256 `26a45d57492a0a768802472a066053329679c9faff143a064baf18dbe0419cdb`，电池 4389mV，`BOOT_EXIT=0`，日志 `C:\Users\Administrator\AppData\Local\Temp\opencode\fastgolden-fix-20261220-boot.log`）。
  - **10:17（启动后约 44 分钟）仍停在早期控制台末帧**：屏幕为 UniXNU 引导菜单背景 + `SWEET EARLY 20: kprintf startup complete` + 引导器静态进度条，无 GUI/主屏；用户反馈“40 分钟还在这个进度，单核跑”。fast-golden 无屏幕日志，该帧不能判断进度；但 44 分钟已超过 12-17 已知成功基线（399s）和慢成功记录（34min，且为 verbose+amp0），**不正常**。下一步需诊断（重启进 fastboot 后 boot diag/0284probe 看是否 HFSINC 复发、心跳是否 A75 空闲/单核、卡在哪阶段）；若继续盲等建议不超过 60 分钟（约 10:33）。
- 2026-12-20 10:17 约 44 分钟仍停在早期帧后，10:19:28.393 再次 `fastboot boot` `out/cepheus/final/0284probe/boot-cepheus-0284probe.img`（SHA `8712f3cf…db9c`，电池 4385mV，`BOOT_EXIT=0`，日志 `C:\Users\Administrator\AppData\Local\Temp\opencode\0284probe-boot-after-reflash.log`）。
- **10:24 探针照片（t≈317s，重刷 golden 后）**：屏幕无 `SWEET HFSINC`/`CRASH`；`SMP` 采样显示 `SpringBoard` 线程 t36–t53 活跃（t=279s）；`SWEET HB up=279s on=0xff a55=768M/48% a75=2419M/100% st=springboard+41s`、`SWEET HB up=309s ... a55=768M/31% a75=710M/77% st=springboard+71s`。说明：干净卷未复发 HFSINC，A75 活跃（非单核），SpringBoard 已启动并在跑；t=317s 仍在基线 399s/GUI 390s 窗口内，继续等待看是否出现 swap/present 或主屏。
- **10:30 探针照片（t≈609s）**：仍无 `SWEET HFSINC`/`CRASH`；顶部出现 iOS 状态栏（`4:03`、电量 `100`）→ 已有 GUI present（状态栏为 SpringBoard/backboardd 绘制）；`SMP SpringBoard` 线程 t39–t55（t=519s，线程 pc 有变化、新线程 t54/t55 出现，非完全死锁）；心跳 t=519 `a55=1785M/100% a75=710M/56% st=springboard+281s`、t=549 `a55=300M/79% a75=710M/63%`、t=579 `a55=940M/68% a75=825M/73%`、t=609 `a55=576M/70% a75=710M/71%`。状态栏时间两照片均 4:03（未确认是否刷新），verbose 日志覆盖主屏无法直接看图标。
- 2026-12-20 10:37:05.871 切静默版 `fast0283`：`fastboot boot out/cepheus/final/fast0283/boot-cepheus-fast0283.img`（boot SHA256 `f3d1fc08bbdc4229811537f8caadca0b67920a16313e858a6b87950b4543040f`，电池 4403mV，`BOOT_EXIT=0`，日志 `C:\Users\Administrator\AppData\Local\Temp\opencode\fast0283-after-golden-fix-boot.log`）。
- **2026-12-20 10:43 用户确认“已经入桌面”**：启动后约 6.6 分钟（≈400s，与 12-17 成功基线 399s 一致）出现主屏图标。**修复成功**：根因是 12-19 强杀导致 userdata 非日志 HFSX 运行时损坏；09:19–09:32 重刷 golden 后 0284probe 无 HFSINC、A75 活跃、SpringBoard/GUI present，10:37 静默 `fast0283` 成功进桌面。当前推荐组合：`fast0283` + 干净 golden userdata。
- 上一轮探针：2026-12-20 09:05:45 `fastboot boot` `out/cepheus/final/0284probe/boot-cepheus-0284probe.img`（SHA `8712f3cf…db9c`，日志 `C:\Users\Administrator\AppData\Local\Temp\opencode\0284probe-boot.log`）。
- **关键发现（09:09 照片，t≈199–205s）**：屏幕被 HFS 运行时损坏日志刷屏：
  `[t=199 s] SWEET HFSINC .../bsd/sweet_hfs/core/hfs_cnode.c:946 pid 117 reason 0`
  `[t=199 s] hfs_mark_inconsistent: Runtime corruption detected on t0 SROOT, fsck will be forced on next mount.`
  同一 pid 117 持续重试/刷屏。位置是 `hfs_getnewvnode` 的 fork blocks/size 一致性检查失败 → 卷上某个 catalog 条目的 fork blocks 与实际大小不符；HFSX 为非日志卷。
- **后续照片（同一 0284probe 启动，t≈348–357s）**：HFSINC 仍持续刷屏（同一 `hfs_cnode.c:946 pid 117 reason 0`）；t=352 `CRASH ShortcutsTopHits sig 9 code 0x0 sub 0x0 ...`，随后 `CRASH ShortcutsTopHits reason ns 7 code 0x3: extension check-in timeout`（SIGKILL/看门狗超时退出）。这是坏卷导致用户态进程读取/check-in 超时的次生症状，进一步说明系统在损坏 HFSX 上无法正常起用户态，但不是独立的根因证据。
- 对照：golden raw `ios18-root-full-fixed.img` 的 `fsck.hfsplus -n` 结果是 `The volume iOSRoot appears to be OK`（干净）；0273/0283 的 HFS 驱动代码相同（0274–0283 未改 sweet_hfs）→ 损坏是**设备运行期写入/强制重启后产生**，不是 golden 镜像本身。
- 推测时间线：12-19 17:53→18:06 重刷 golden 后文件系统是干净的；18:06 冷启动首启在写 `/private/var` 运行期数据，18:24 被长按电源强制重启（非正常卸载）→ 非日志 HFSX 目录损坏；之后所有启动都在损坏卷上运行，`hfs_mark_inconsistent` 置位且没有 fsck 修复，导致文件查找反复失败/刷屏，SpringBoard 无法显示主屏（黑屏+Home Indicator）。
- 修复方向：重新回刷干净 golden userdata，然后启动 `fast-golden 0273amp1`，**冷启动期间不要按电源/强制重启，至少等 30 分钟**。
- 电量：fastboot 报告 4390mV；iOS 显示 1%（假读数，一直插电）。
- golden 校验：golden userdata SHA256 `0750e9ca5171...` 文件未改动。
- 已备好快速探针镜像：`out/cepheus/final/0284probe/boot-cepheus-0284probe.img`（SHA256 `8712f3cf9a2c72f1140a3ff09dc0d58567f410f61e6eb7263a2d93c323d6db9c`），基于 0283 diag 内核：恢复 `_sweet_crash_log` 与 `CRASH %` 输出、保留 `-v` bootlog 不停止、args 开启 `sweetsample=SpringBoard,backboardd`、`sweetscan=boardboardd,SpringBoard`、`sweethidtest=5`。

## 最近构建
- diag0280：boot `out/cepheus/final/diag0280/boot-cepheus-diag0280.img` SHA `3eb69728f8272d7e8bfdcac0a6b21b6b1ac2b1d233a7b462973be60c42e85a2e`；kernel `12e7c8c29d01c2a9caff05485ebf5b603fb66b4879cbde706dd798ee4592bab5`；CI `50205754027` success。
- diag0281：boot `out/cepheus/final/diag0281/boot-cepheus-diag0281.img` SHA `bbf05e4c50d9ce51069a1dfe74d530d5dcb529ab056a4aee50bdce36f7ba8cf1`；kernel `272b8deaa1820ee89a23c5881cdde87475aed289c982290ca65054490de4e188`；CI `50213679192` success。
- fast0281（静默 UI 备用）：boot `out/cepheus/final/fast0281/boot-cepheus-fast0281.img` SHA `da39878e528e0f6dcc5813dc4e1cfd02d631214845fc27097e0f9677f394ab95`；kernel `6d503821eec8eb7933b4d0b4bb43dc57beb24042224d624953c80ec13da82951`。
- 0281 改动：仅修 `SweetHIDButtons` 释放/状态机——`key()` 非阻塞、workloop 定时器 `reportFired` 1ms 下发 down、满 80ms 强制发 `{2,0x0}` release 并复位 bitmask/状态；其余 0280 参数未改。

## 历史卡点（0280/0281，保留）
- 当前状态：见上方“golden 恢复结果（2026-12-19）”。
- P1 按键阶段**未通过**：0280 已到 `IOHIDEventDriver`（解析 report id=2、page=0xc usage 0xe9/0xea/0x30、1 clients、无 panic），但 down/up 都是 `phase=0`；亮屏桌面仍无音量条、电源键不立即熄屏。
- 0280 还出现：t=644 音量加只有 down/bits=0x4/phase=0，到 t=653 心跳未见 down=0/up/bits=0x0 释放行，后续按键无反应（释放行缺失/状态机可能卡住）。
- 下一步唯一变量候选：先验证 diag0281 每次按键都有 down 与约 80ms 后 `bits=0x0` release、后续 `SWEET KEYS` 持续；若 UI 仍无反应，再单独改 down phase=1 / up phase=4，不改 Usage Pair/Descriptor/backboardd/触摸。
- 失败回退：`scripts/rollback_golden.sh`（只 `fastboot boot` fast-golden，不刷写 userdata）。

## 2026-12-20 成功固化、Git 上传与清理
- **10:45 用户确认电源键正常**（熄屏/亮屏切换可用）→ 主屏 + 电源键轻量验证通过；当前设备运行 `fast0283` + 干净 golden userdata。
- **Git 上传**：本地 `repos/UniXNU-cepheus1` 全量提交 `65fd2840b70c72704186aa7a08067a6d4eb0fd4f`（275 files，含 0001–0283 patches、SweetHID/SweetFramebuffer/video_console 源码、board/ADT/userdata 脚本、workflows、STATE/HANDOFF 等文档）；推送到 `https://github.com/sir666624/cepheus-xnu` 分支 `cepheus-ios18`（原 `main` CI 补丁分支保持不变；didazhiqian/UniXNU-cepheus1 无 push 权限）。
- **文件备份**：`D:\mi9-backups\cepheus-ios18-20261220\`（约 31.45 GB；`images` 含全部 final 镜像与 golden，`work` 中间产物/内核/脚本，`repo-out` 旧构建输出，`firmware` 原 IPSW，`docs` 文档，`evidence` 日志/照片/opencode 会话 DB 快照，`git` 完整 bundle）；golden 备份 SHA256 复核 `0750e9ca…` 一致；详见该目录 `README.md` 与 `SHA256SUMS.txt`。`work/scripts` 中 40 个历史脚本的硬编码 GitHub token 已脱敏为 `<REDACTED_GITHUB_TOKEN>`。
- **工作路径清理（E:）**：删除旧测试 `out/cepheus/final/fastkey/userdata-root-ios18-swapfix.simg`（15 GB）；IPSW 移入备份；清理 `work` 的旧 backups/tools/venvs/临时目录/旧版本源码（保留 `src-0273/0283/0284`、`scripts`、`logs` 与文档）、`repos/UniXNU-cepheus1/out`（820 MB）、旧仓库克隆与 `tools` 安装包；删除根目录两个 0 字节异常文件。E: 可用空间 70.9 GB → 229.7 GB。
- **WSL 清理**：删除 `/home/ubuntu/ios18-build` 中 p1key08/p1key12、fixed/swapfix/golden 大镜像（保留 `ios18-root-full-fixed.img`、`systemos-placeholder-4g.img` 与日志），清空 `/tmp`（16 GB）和 apt 缓存；保留 `ios18-staging`（16 GB）便于重建；WSL 内占用 193 GB → 41 GB。关闭 WSL 后 `diskpart compact vdisk` 压缩 `E:\WSL\Ubuntu2404\ext4.vhdx`：184.05 GB → 50.67 GB（释放 133.38 GB）。
- 约束不变：golden `out/cepheus/final/fastkey/userdata-root-ios18-golden.simg` 仍为 SHA256 `0750e9ca5171504373ce0b39516a9c288d7a801ec86d35a8eb558d58f83423a6`；不要覆盖；避免系统写入活跃时长按强杀。
