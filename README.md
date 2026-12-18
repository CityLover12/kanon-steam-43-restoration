# Kanon Steam 4:3 Restoration & Retro Border Mod (v2.2)

由于在浏览 CG 时发现画面居然可以滚动，才发现 Steam 版《Kanon》为了强行适配 16:9，把原本完整的 4:3 剧情 CG 和日常背景都上下裁切了一大截。少了太多画面细节实在受不了，于是借助 AI 辅助开发了这套 **零修改 `Kanon.exe`** 的 4:3 完整画面高清还原 + 2000 年复古场景自适应边框补丁。

> **直达下载**：前往本仓库 [**Releases 页面**](https://github.com/CityLover12/kanon-steam-43-restoration/releases/latest) 下载完整版 `Kanon-43-Full-Remaster-v2.2.zip`（约 221 MB，无密码，内含中文安装说明与一键备份/卸载脚本）。

---

## 画面对比

### 1. 剧情 CG 对比（Steam 16:9 裁切 vs 4:3 完整还原）

| Steam 原版（16:9 上下裁切） | 本补丁还原（4:3 完整画面） |
| :---: | :---: |
| ![Steam 16:9 CG 1](docs/images/cg1_steam_16x9.jpg) | ![Restored 4:3 CG 1](docs/images/cg1_restored_4x3.jpg) |
| ![Steam 16:9 CG 2](docs/images/cg2_steam_16x9.jpg) | ![Restored 4:3 CG 2](docs/images/cg2_restored_4x3.jpg) |

### 2. 日常背景对比（Steam 16:9 裁切 vs 老版 4:3 超分高清化）

解包发现 Steam 版的 CG 原图本身是完整的 `1280×960`，但日常背景在游戏包里就已经被裁死了（`1280×720`）。于是从老 PC 版提取出全部 **102 张 `640×480` 完整 4:3 背景**，经 `IllustrationJaNai V3` 4× 超分至 `2560×1920`，再用 Lanczos 算法精缩 50% 回原生 `1280×960`，并无损纵向补齐了 Steam 版新增的全部 **28 张差分背景**（11 张卧室窗帘、夜雪喷泉、飘雪、黄昏等），最大程度还原老版构图与清晰度。

| Steam 原版日常背景（16:9 裁切） | 4:3 高清完整日常背景（`1280×960`） |
| :---: | :---: |
| ![Steam 16:9 BG](docs/images/bg_steam_16x9.jpg) | ![Restored 4:3 BG](docs/images/bg_restored_4x3.jpg) |

### 3. 解决 4:3 黑边：2000 年复古场景自适应边框

4:3 画面在现代宽屏上会有左右大黑边，参考主机版复古游戏（如《传说之下》）的思路，将黑边设计成了 2000 年代动画质感的视觉边框，并内置 **130 张实景背景精确指纹匹配**：卧室自动切温馨木质窗框，关灯/夜晚切护眼低亮月光暗木或深冬夜雪，晴雪配霜雪白蕾丝，黄昏配暖金夕阳框（0.45 秒平滑过渡）。

| 经典纯黑边（`BlackBars`） | 16:9 复古边框实机效果 | 16:10 宽屏自适应效果 |
| :---: | :---: | :---: |
| ![Pure Black Bars](docs/images/ingame_blackbars.jpg) | ![Retro Border 16:9](docs/images/ingame_border_16x9.jpg) | ![Retro Frame 16:10](docs/images/ingame_frame_16x10.jpg) |

---

## 核心特性（v2.2 完整版）

* **210 张 4:3 高清日常背景（`BGCG.PAK`）**：102 张老版 4:3 原画 4× 超分精缩至 `1280×960` + 28 张 Steam 新增差分补齐 + 75 张原生高清日期字卡保留。
* **97 张剧情 CG + 46 张表情差分完整还原**：游戏内全程以 4:3 完整构图居中显示，同时保留 CG 鉴赏界面的原生鼠标滚轮缩放与拖动查看。
* **130 实景场景自动换框 + 5 种边框模式**：支持随时一键切换，且支持往 `cg_frames/` 放入自制 `1920×1080` 图片热重载。
* **零修改 `Kanon.exe`**：完整保留 Steam 官方简体中文、现代高清 UI、对话框透明度实时滑块与手柄支持；实测 **正常记录 Steam 时长、正常掉卡、正常解锁 Steam 成就**。
* **全分辨率与窗口支持**：自动适配 16:9 / 16:10 / 21:9 屏幕，全屏与任意大小窗口模式均有效。

### v2.2 已修复的已知问题
1. 修复人物立绘切入、CG 叠化、缩放抖动与百叶窗转场时瞬间闪回 16:9 的问题（基于 `ExecuteCommandList` 后置精准顶点重映射）。
2. 修复窗口化模式下缩放失效及 `F10` 触发系统菜单导致手柄失灵的问题（已改绑至 `F11`）。
3. 修复退出游戏后 Steam 仍显示「运行中」的问题（安全释放全部 D3D11 资源并规避 Loader Lock）。

---

## 下载与安装

### 下载
前往 [**Releases (v2.2)**](https://github.com/CityLover12/kanon-steam-43-restoration/releases/latest) 下载完整版压缩包 `Kanon-43-Full-Remaster-v2.2.zip`（约 221 MB，无解压密码，建议使用 7-Zip 解压）。

### 安装方式
* **方式一（推荐，一键自动备份安装）**：
  1. 将压缩包完整解压到任意临时文件夹；
  2. 双击运行 **`一键安装(自动备份原版).bat`**，按提示确认或拖入 Steam 的 `Kanon` 游戏根目录；
  3. 脚本会自动将原版 `files\image\BGCG.PAK` 备份为 `BGCG.PAK.orig` 并部署全部文件，直接从 Steam 启动游戏即可。
* **方式二（手动复制）**：
  1. 在 Steam 右键《Kanon》→「管理」→「浏览本地文件」打开 `Kanon.exe` 所在目录（建议先手动备份 `files\image\BGCG.PAK`）；
  2. 将压缩包内的 `d3d11.dll`、`kanon_cg_frame.ini`、`cg_frames` 和 `files` 文件夹覆盖至 `Kanon.exe` 同级目录；
  3. 直接从 Steam 启动游戏（无需设置任何启动项）。

### 卸载还原
双击运行 **`一键卸载还原.bat`**；或手动删除 `d3d11.dll`、`kanon_cg_frame.ini`、`cg_frames` 文件夹并在 Steam 中「验证游戏文件的完整性」。

---

## 游戏内快捷键

| 快捷键 | 功能说明 |
| :---: | :--- |
| **`F6`** | 一键开关补丁（在「4:3 完整画面」与「Steam 原版 16:9」之间瞬切对比） |
| **`F7`** | 循环切换 5 种模式：`AutoTheme`（场景自动换框） / `Hybrid`（实时画面模糊 + 复古粗边框） / `FrameImage`（固定自定义边框图） / `AmbientBlur`（同色调模糊延展） / `BlackBars`（纯黑边） |
| **`F8`** | `Hybrid` 模式下切换 5 套复古粗边框；其他模式下切换 `cg_frames/` 内的边框背景图 |
| **`F9`** | 游戏内热重载 `kanon_cg_frame.ini` 与 `cg_frames/` 内的图片（放入自制 `1920×1080` PNG/JPG 无需重启） |
| **`F11`** | 一键开关「场景自动匹配边框（`AutoTheme`）」 |

---

## 从源码编译

本仓库开源了 `d3d11.dll` 代理补丁的全部 C++17 源码（无第三方外部库依赖，静态链接运行库，与系统 `System32\d3d11.dll` 保持 51/51 导出表序号一致）。

1. 安装 **MSYS2 (UCRT64)** 或任意 64 位 **MinGW-w64 (`g++`)** 并加入 `PATH`（或通过 `-GppPath` 指定路径）；
2. 在仓库根目录执行 PowerShell 编译脚本：
   ```powershell
   .\build.ps1
   ```
3. 编译生成的 `build\d3d11.dll` 可配合 `assets\kanon_cg_frame.ini` 直接部署至游戏目录。

---

## 其他提示

* 如需在 2K / 4K 高分屏上进一步提升立绘与文字锐度，可搭配 **Magpie** 等实时超分辨率工具使用。
* 游玩中如发现 1 月 13 日～1 月 27 日男主佑一没有配音，为官方自 PSP 移植版以来的部分语音设定，非补丁 Bug。
* 本项目仅包含原创补丁代码与配置（MIT License）；原版《Kanon》游戏版权归 Key / VisualArts 所有，请支持 Steam 正版。
