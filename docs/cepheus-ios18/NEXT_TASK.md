# NEXT_TASK（只保留一个当前任务）

## 当前任务：已成功进桌面并确认电源键 — 保持稳定，按需复测
- **结果（2026-12-20）**：10:37:05.871 `fastboot boot out/cepheus/final/fast0283/boot-cepheus-fast0283.img`（boot SHA256 `f3d1fc08bbdc4229811537f8caadca0b67920a16313e858a6b87950b4543040f`，电池 4403mV，`BOOT_EXIT=0`）→ 10:43 用户确认进入桌面（约 6.6 分钟/≈400s）；10:45 用户确认电源键熄屏/亮屏正常。
- 根因：12-19 强制重启导致 userdata 非日志 HFSX 运行时损坏（`SWEET HFSINC ... hfs_cnode.c:946`）；09:19–09:32 重刷 golden 修复（305/305 OKAY，`FLASH_EXIT=0`，golden SHA `0750e9ca5171…` 未变）。
- 当前可用组合：`out/cepheus/final/fast0283/boot-cepheus-fast0283.img` + `out/cepheus/final/fastkey/userdata-root-ios18-golden.simg`。
- 已交付：
  - Git：`https://github.com/sir666624/cepheus-xnu` 分支 `cepheus-ios18`，commit `65fd2840b70c72704186aa7a08067a6d4eb0fd4f`（原 `main` 保持 CI 补丁分支）。
  - 备份：`D:\mi9-backups\cepheus-ios18-20261220\`（`README.md` + `SHA256SUMS.txt`，含 golden 备份、全部镜像、work、证据、opencode 会话 DB 快照、git bundle）。
  - 清理：E: 可用 229.7 GB；WSL `ext4.vhdx` 184.05→50.67 GB（WSL 内占用 41 GB）。
- 后续（非必须，避免强杀）：
  1. 如需重启复测：先正常熄屏/等待写入静默，再进 fastboot `fastboot boot` 同一 `fast0283`；不要长按电源强杀，避免 HFSX 再次损坏。
  2. 若再次失败先拍照并用 `0284probe` 看 `HFSINC`/`CRASH`/`SMP` 心跳，不要盲目重刷。
  3. 若需重建：WSL 保留 `ios18-root-full-fixed.img`、`ios18-staging`、`cepheus-fw/rom/src`；IPSW 在备份 `firmware\`；golden 勿覆盖。
- 约束：不要覆盖 golden；不要用 p1key08/p1key12；不要刷其他分区；`work/scripts` 中历史 token 已脱敏，需用 `GH_TOKEN` 环境变量。
