# StackChan 自定义大脸皮肤固件（GitHub Actions 云端自动编译）

基于官方开源 `m5stack/StackChan`（ESP-IDF `v6.1`）构建的轻量覆盖层仓库：
- **100% 保留官方特性**：双舵机随机动作、摸头互动、11 项硬件 MCP（转头/蓝灯）、全部原厂 App、飞牛小智快脑、Home Assistant 与 Antigravity 慢脑。
- **自定义满屏大脸皮肤 + 极简状态层**：
  - 全屏 `320×240` LVGL 9 RGB565 免解码秒刷表情（`neutral` 待机、`blink` 自动随机眨眼、`speaking` 说话张闭嘴、`happy` 开心、`thinking` 思考、`sad` 委屈泪眼）。
  - 左上角状态胶囊（🔴 `录音中` / 🟡 `思考中` / 🔵 `说话中` / 🩵 `我在听`）、右上角思考云（`...` + `?`）、左下角可点击 **`结束`** 胶囊按钮、右下角留白。
- **安全无损刷机**：只写 `ota_0 (0x20000)` 和 `assets (0xA00000)`，**绝不触碰 `nvs (0x9000)`**（保留 Wi-Fi、飞牛 OTA、舵机零点）。

## 日常换肤 / 加新皮肤（30 秒搞定）

1. 在 `skins/` 下新建文件夹（或替换 `skins/catgirl/` 内的图片），放入以下 4:3 图片（支持 `.jpg` / `.png`）：
   - `neutral.jpg`（必填：待机正脸）
   - `blink.jpg`（闭眼 / 眨眼）
   - `speaking.jpg`（说话张嘴）
   - `happy.jpg`（开心）
   - `thinking.jpg`（思考）
   - `sad.jpg`（委屈泪眼）
2. `git add . && git commit -m "update skin" && git push`（或在 GitHub 网页端 **Actions → Build StackChan Custom Firmware → Run workflow** 选择皮肤名手动触发）。
3. 约 4~6 分钟后在 Actions 页面下载产出的 **`stackchan-firmware-<skin>`** 压缩包并解压。
4. 双击解压目录里的 **`flash-avatar-firmware.cmd`**，输入底座 USB 串口号（如 `COM5`）一键烧录即可。
