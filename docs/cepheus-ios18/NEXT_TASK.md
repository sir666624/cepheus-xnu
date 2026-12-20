# NEXT_TASK（只保留一个当前任务）

## 当前任务：已进入桌面 — 验证稳定性与按键，记录成功证据
- **2026-12-20 10:43 用户确认“已经入桌面”**：10:37:05.871 `fastboot boot out/cepheus/final/fast0283/boot-cepheus-fast0283.img`（boot SHA256 `f3d1fc08bbdc4229811537f8caadca0b67920a16313e858a6b87950b4543040f`，电池 4403mV，`BOOT_EXIT=0`，日志 `C:\Users\Administrator\AppData\Local\Temp\opencode\fast0283-after-golden-fix-boot.log`）后约 6.6 分钟（≈400s）出现主屏图标。
- 根因确认：12-19 强杀导致 userdata 非日志 HFSX 运行时损坏（`SWEET HFSINC ... hfs_cnode.c:946`）；09:19:57–09:32:44 重刷 golden（305/305 OKAY，`FLASH_EXIT=0`，golden SHA `0750e9ca5171…` 未变）修复；0284probe 验证无 HFSINC、A75 活跃、SpringBoard/GUI present；静默 fast0283 成功进桌面。
- 当前可用组合：`out/cepheus/final/fast0283/boot-cepheus-fast0283.img` + 干净 golden userdata。
- 下一步（不强制重启、不刷写）：
  1. 请用户拍照记录主屏图标（作为成功证据）。
  2. 测试电源键熄屏/亮屏（0283 已含 `sweet_fb_power_key_toggle`）；确认按键/桌面稳定，避免长按强制重启导致 HFSX 再次损坏。
  3. 更新 `STATE.md` / `HANDOFF.md` / `STAGE-GATE.md` 及 `fast0283/README.md` 记录成功时间与组合。
- 约束：golden userdata 文件不要覆盖；不要再用 p1key08/p1key12；不要刷其他分区；不要在系统写入活跃时长按电源强杀。
