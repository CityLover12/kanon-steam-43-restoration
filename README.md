# Kanon Steam 4:3 完整画面 + 复古边框补丁 (v2.2)

由于在浏览 CG 时发现画面居然可以滚动，才发现 Steam 版《Kanon》把原本完整的 4:3 剧情 CG 和日常背景都上下裁切成了 16:9。本补丁可在**不修改 `Kanon.exe`** 的前提下，还原全量 4:3 完整画面，并为宽屏左右黑边提供 2000 年复古风格的场景自适应装饰边框。

> **立即下载**：前往本仓库 [**Releases 页面**](https://github.com/CityLover12/kanon-steam-43-restoration/releases/latest) 下载 `Kanon-43-Full-Remaster-v2.2.zip`（完整版约 221 MB，无密码，内含中文安装说明与一键安装/卸载脚本）。

---

## 效果对比

### 1. 剧情 CG（Steam 16:9 裁切 vs 4:3 完整还原）

| Steam 原版（16:9 上下裁切） | 本补丁还原（4:3 完整画面） |
| :---: | :---: |
| ![Steam 16:9 CG 1](docs/images/cg1_steam_16x9.jpg) | ![Restored 4:3 CG 1](docs/images/cg1_restored_4x3.jpg) |
| ![Steam 16:9 CG 2](docs/images/cg2_steam_16x9.jpg) | ![Restored 4:3 CG 2](docs/images/cg2_restored_4x3.jpg) |

### 2. 日常背景（Steam 16:9 裁切 vs 4:3 高清完整背景）

| Steam 原版日常背景（16:9 裁切） | 4:3 完整高清日常背景 |
| :---: | :---: |
| ![Steam 16:9 BG](docs/images/bg_steam_16x9.jpg) | ![Restored 4:3 BG](docs/images/bg_restored_4x3.jpg) |

### 3. 4:3 宽屏边框效果（支持纯黑边 / 复古装饰边框随时切换）

| 经典纯黑边（`BlackBars`） | 16:9 复古边框效果 | 16:10 宽屏自适应效果 |
| :---: | :---: | :---: |
| ![Pure Black Bars](docs/images/ingame_blackbars.jpg) | ![Retro Border 16:9](docs/images/ingame_border_16x9.jpg) | ![Retro Frame 16:10](docs/images/ingame_frame_16x10.jpg) |

---

## 补丁功能

* **全量 4:3 完整画面**：完整还原 97 张剧情 CG（含 46 张表情差分）与 210 张 4:3 高清日常背景（含全部 Steam 版新增窗帘/雪景/黄昏差分）。
* **场景自动匹配复古边框**：根据卧室、雪景、黄昏、夜晚等 130 张实景自动平滑切换对应氛围边框（支持自定义 `1920×1080` 边框图）。
* **完美兼容 Steam 原版体验**：不修改 `Kanon.exe`，保留官方简体中文、现代高清 UI、对话框透明度滑块与手柄支持；实测**正常记录 Steam 游玩时长、正常掉卡、正常解锁 Steam 成就**。
* **全屏幕与窗口自适应**：自动适配 16:9 / 16:10 / 21:9 屏幕，全屏与任意大小窗口模式均生效。

### v2.2 已修复问题
1. 修复人物立绘切入、CG 转场与百叶窗过渡时瞬间闪回 16:9 的问题。
2. 修复小窗口模式失效及按键与手柄冲突问题。
3. 修复关闭游戏后 Steam 仍显示「运行中」的问题。

---

## 下载与安装

### 1. 下载压缩包
前往 [**Releases (v2.2)**](https://github.com/CityLover12/kanon-steam-43-restoration/releases/latest) 下载 `Kanon-43-Full-Remaster-v2.2.zip`（约 221 MB）。
* 本压缩包**无解压密码**，如遇到提示需要解压码或解压报错，请使用 **7-Zip** 解压。

### 2. 安装方法（二选一）

**方式一：一键自动安装（推荐，会自动备份原版）**
1. 将压缩包完整解压到任意临时文件夹（请勿在压缩软件内直接双击运行）。
2. 双击运行 **`一键安装(自动备份原版).bat`**，按提示确认或将 Steam 的 `Kanon` 游戏文件夹拖入窗口后回车。
3. 脚本会自动将原版 `files\image\BGCG.PAK` 备份为 `BGCG.PAK.orig` 并完成部署，之后直接从 Steam 启动游戏即可。

**方式二：手动复制安装**
1. 在 Steam 右键《Kanon》→「管理」→「浏览本地文件」，打开 `Kanon.exe` 所在目录（建议先手动备份 `files\image\BGCG.PAK`）。
2. 将压缩包解压出的 `d3d11.dll`、`kanon_cg_frame.ini`、`cg_frames` 和 `files` 文件夹全部覆盖至 `Kanon.exe` 同级目录。
3. 直接从 Steam 启动游戏即可生效（无需任何启动项）。

### 3. 卸载与还原
双击运行压缩包内的 **`一键卸载还原.bat`**；或手动删除游戏目录下的 `d3d11.dll`、`kanon_cg_frame.ini`、`cg_frames` 文件夹，并在 Steam 中「验证游戏文件的完整性」。

---

## 游戏内快捷键

| 快捷键 | 功能说明 |
| :---: | :--- |
| **`F6`** | 自由切换「4:3 完整画面」与「Steam 原版 16:9」 |
| **`F7`** | 循环切换 5 种边框模式（场景自动换框 / 实时画面模糊+复古粗边框 / 固定自定义边框图 / 同色调模糊延展 / 经典纯黑边） |
| **`F8`** | 切换不同款式的复古粗边框或 `cg_frames` 内的边框背景图 |
| **`F9`** | 游戏内热重载配置文件与 `cg_frames` 图片（放入自己的 `1920×1080` PNG/JPG 无需重启游戏即生效） |
| **`F11`** | 一键开关「场景自动换框」 |

---

## 其他提示

* 如需在高分屏下进一步提升立绘与字体清晰度，可搭配 **Magpie** 实时超分辨率工具使用。
* 游玩中若发现 1 月 13 日～1 月 27 日男主佑一没有配音，是官方移植版自带设定，非补丁 Bug。
* 如有新 Bug 或边框建议，欢迎在 [Issues](https://github.com/CityLover12/kanon-steam-43-restoration/issues) 反馈。
