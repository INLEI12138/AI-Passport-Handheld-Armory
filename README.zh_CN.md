# AI Passport 掌上军械库

[English](README.md) | 中文

把 FoloToy AI Passport（ESP32-C3、240×320 屏、三个按键）变成掌上打靶机。侧视角像素画风，开火、抛壳、换弹全程有动画，每把枪都有自己的合成枪声。

![界面截图](media/screens.png)

界面有**中文版和英文版**，由同一份代码编译，见[刷机](#刷机)。

## 枪械图鉴

12 把枪，分 5 类：

| 分类 | 武器 |
| --- | --- |
| 手枪 | GLOCK 18C（可切全自动）、P320 |
| 突击步枪 | X95、MCX、QBZ-191、AK-47 |
| 战斗步枪 | XM7（带消音器）、G28 |
| 冲锋枪 | MP5、Vector、MP7A1 |
| 霰弹枪 | AA-12（全自动，抛红色霰弹壳） |

![像素枪械图鉴](media/gallery.png)

| AK-47：前挂后卡换弹 | GLOCK 18C：套筒后坐、枪管上翘 | AA-12：红色霰弹壳 |
| --- | --- | --- |
| ![](media/ak47-anim.gif) | ![](media/glock18c-anim.gif) | ![](media/aa12-anim.gif) |

## 刷机

仓库里有编译好的合并固件，任选一个从地址 **0x0** 整片刷入：

| 界面语言 | 固件 |
| --- | --- |
| 中文 | [`firmware/AI-Passport-Armory-full-0x0.bin`](firmware/AI-Passport-Armory-full-0x0.bin) |
| 英文 | [`firmware/AI-Passport-Armory-full-0x0-en.bin`](firmware/AI-Passport-Armory-full-0x0-en.bin) |

![英文界面](media/screens-en.png)

- 设备用的是 ESP32-C3 原生 USB（USB Serial/JTAG），波特率不影响连接，刷写一般用 460800。设备不出现时，检查 USB 线能不能传数据，换个 USB 口，再看设备管理器里有没有新串口。
- 命令行：

  ```bash
  esptool.py --chip esp32c3 write_flash 0x0 firmware/AI-Passport-Armory-full-0x0.bin
  ```

- 也可以用浏览器版的 Espressif esptool（Chrome / Edge）：选好端口，地址填 `0x0`，再选这个 bin 文件。

## 操作

设备右侧三个键，从上到下依次是 ▲、▼、OK。

| 页面 | ▲ | ▼ | OK |
| --- | --- | --- | --- |
| 分类 | 上一类 | 下一类 | 进入该分类的军械库 / 设置页 |
| 设置 | 音量 +1 | 音量 −1（0 = 静音） | 保存并返回分类 |
| 军械库（选枪） | 本分类上一把；长按：回分类 | 本分类下一把 | 装备，进入靶道 |
| 靶道（射击） | 单击：切换射击模式；长按：打开换枪菜单 | 换弹匣 | 按住：扣扳机 |
| 换枪菜单 | 上移；长按：关闭菜单 | 下移 | 换上选中的枪（列出同分类的枪，末尾是“返回军械库”“选择分类”） |

- 靶道页屏幕最右侧对着三个键显示灰色小字提示（“切换模式 / 长按退出”“换弹”“射击”）。按住射击时隐藏，松开 0.7 秒后再显示。

![按键提示](media/key-hints.png)

- 射击模式：
  - 单发：按一次打一发。
  - 全自动：按住连射，射速按每把枪的设定，Vector 和 GLOCK 18C 是 1200 发/分。
  - 默认模式：步枪类（X95、MCX、XM7、QBZ-191、AK-47）和 Vector、MP7 进靶道默认全自动；GLOCK 18C、MP5、AA-12 默认单发；G28、P320 只有单发。
- 打空后弹药数变红闪烁，提示换弹。有套筒的枪会挂机（套筒停在后方），换弹后自动释放。

## 特点

- **换弹动作**：
  - 直插式弹匣从弹匣井滑出/插入。
  - AK-47、QBZ-191 是前挂后卡：先向前转出，新弹匣挂住前端再向后转进去。
  - 手枪弹匣沿握把角度掉出。
- **枪机与套筒**：
  - 很多步枪和冲锋枪开火时，抛壳窗防尘盖弹开，窗内枪机前后运动，弹壳从窗口抛出。
  - 手枪套筒会后坐；GLOCK 18C 后坐时枪管微微上翘。
  - 高射速全自动时，套筒行程上会叠虚影，表现快速往复。
- **弹壳**：按口径区分。手枪/冲锋枪短，步枪中等，战斗步枪长；霰弹壳更粗，红色塑料壳身带铜壳头。
- **音效**：
  - 按枪种程序合成：9mm、5.56/5.8、7.62、带消音器步枪、带消音器冲锋枪、12 号霰弹，另有拔弹匣、插弹匣、枪机复进、空仓扣扳机的声音。
  - 全自动连射时声音叠加，每发音高略有变化。
  - 枪声按每发的理论开火时刻排期，一帧跨过几个射击间隔就补打几发，节奏等于射速，不受屏幕帧率影响。
- **设置**：分类列表最下面是“设置”。音量 0–10 档（每档 3 dB），调节时用当前武器的枪声试听，保存在 NVS 里，断电不丢。
- **省电**：
  - 音频芯片平时休眠，只在发声时唤醒。
  - 30 秒不操作自动息屏，按任意键亮屏；亮屏这一下不会开火或切枪。
  - 再过 2 分钟无操作就深度睡眠，按任意键唤醒后回到睡前的枪和页面。

## 关于素材

- **真枪照片没有放进仓库。** 导入时用的源照片是网上的第三方产品图，`.gitignore` 已经屏蔽了 `assets/weapons/user/`。仓库里只有导入工具生成、并经过像素化重绘的图层：
  - `main/generated/weapon_data.c`：固件编译用。
  - `assets/weapons/pixel/`：每把枪一张，用来预览。

  所以直接编译不需要原图。想重新导入或修改某把枪，要先在本地把自己的图片放进 `assets/weapons/user/`，文件名对应 `assets/weapons/weapons.json` 里的 `image` / `mag.image`。
- `assets/weapons/user/aa12-mag-drawn.png` 是 `tools/draw_box_mag.py` 画的，是本项目原创。
- 枪声和换弹声全部由 `tools/sfx_synth.py` 程序合成，不含任何录音素材。
- 中文字体是思源黑体的 GB2312 子集（SIL OFL 1.1，许可证见 `assets/fonts/`）。

## 导入自己的武器

1. 准备侧视图：枪口朝右（朝左就在清单里写 `"flip": true`），透明 PNG 或纯色背景都行，放到 `assets/weapons/user/`。
2. 在 `assets/weapons/weapons.json` 里加一项：

   ```json
   {
     "id": "my-gun",
     "name": "我的手枪",
     "category": "手枪",
     "image": "user/my-gun.png",
     "capacity": 17,
     "rpm": 450,
     "modes": ["semi"],
     "mag": { "box": [140, 262, 160, 148], "inside_grip": true },
     "slide": { "box": [116, 92, 520, 98] }
   }
   ```

   常用字段如下（坐标都是原图像素）：

   | 字段 | 说明 |
   | --- | --- |
   | `mag.box` / `mag.poly` | 手动框选弹匣 `[x, y, 宽, 高]`，弯弹匣用多边形 `[[x,y], …]`（必填） |
   | `mag.image` | 单独的弹匣图片，用作换弹时下落/插入的弹匣；可配 `angle`、`scale`、`offset`、`brightness`、`saturation` 微调；`background: "saturated"` 用于斑点背景上的彩色弹匣 |
   | `mag.style` | `straight`（默认）或 `rock`（AK 式前挂后卡），`mag.pivot` 指定前挂钩位置 |
   | `mag.inside_grip` / `mag.drop_angle` | 手枪弹匣藏在握把里；弹匣沿自身轴线滑出的倾角 |
   | `mag.grow` | 弹匣框外扩几像素，去掉枪身上残留的描边细线 |
   | `slide.box` | 套筒框，填了才有套筒往复与空仓挂机 |
   | `port.box` | 抛壳窗框：开火时防尘盖弹开、枪机往复、弹壳从这里抛出 |
   | `group` | `pistol` / `assault` / `battle` / `smg` / `shotgun`，不填按 `category` 推断 |
   | `modes` / `default_mode` | `semi` / `burst` / `auto`，以及进入靶道时的默认模式 |
   | `sound` | `{"preset": …, "pitch": 1.0}`，预设：`pistol_9mm`、`pistol_auto`、`smg_9mm`、`rifle_556`、`rifle_58`、`battle_762`、`suppressed_rifle`、`suppressed_smg`、`shotgun_12g` |
   | `shell` | 弹壳外观 `{"len", "thick", "color", "head"}` |
   | `crop` / `rotate` / `coords` / `erase` | 裁剪、转正斜摆的照片、坐标按原图填写、涂掉水印 |
   | `attachments` | 从别的图片抠配件装上（瞄具、消音器…） |
   | `art` | 像素画调色：`warm`、`remap`、`steel_hues` |
   | `desaturate` | `{"keep": [多边形…]}`：多边形以外去色，去掉锈迹 |
   | `recoil` / `muzzle` / `eject` | 后坐量、枪口与抛壳口坐标 |

3. 运行导入工具（需要 Python 3 和 `pip install pillow fonttools numpy scipy`；有新字时需要 Node.js）：

   ```bash
   python3 tools/weapon_import.py
   ```

   预览在 `build/weapon-preview/`：`<id>-layers.png` 是框选与图层，`<id>-anim.gif` 是开火和换弹动画。
4. 编译合并固件（ESP-IDF v5.5.3）：

   ```bash
   source <ESP-IDF-v5.5.3>/export.sh
   ./tools/validate.sh --firmware                # 中文界面：build/FoloToy-AI-Passport-full.bin
   APP_LANG=en ./tools/validate.sh --firmware    # 英文界面：build/FoloToy-AI-Passport-full-en.bin
   ```

   界面语言是编译期选项（`main/Kconfig.projbuild` 的 `APP_LANGUAGE`，英文版叠加 `sdkconfig.lang_en`）。界面文案统一写成 `TR("中文", "English")`（`main/app_lang.h`）。英文类别名由导入工具按 `category` 查表生成，查不到时在清单里加 `"category_en"`。

## 代码结构

| 路径 | 内容 |
| --- | --- |
| `main/app_ui.c` | 分类、设置、军械库、靶道四页 LVGL 界面 |
| `main/app_lang.h`、`main/Kconfig.projbuild` | 编译期界面语言（中文 / 英文） |
| `main/weapon_model.c/.h` | 射击/换弹状态机与动画姿态，纯逻辑，有 host 测试 |
| `main/sfx.c/.h`、`main/sfx_mix.c/.h` | 音频任务、混音器（多声部叠加、按理论时刻排期、实测采样率纠偏） |
| `main/main.c` | BSP 初始化、按键队列、息屏与深度睡眠 |
| `main/generated/` | 导入工具生成的像素图层、音效与字体子集，不要手改 |
| `tools/weapon_import.py` | 电脑端导入工具 |
| `tools/sfx_synth.py` | 枪声合成 |
| `tools/weapon_preview.c` | 电脑端动画预览渲染器 |
| `tests/` | host 单元测试；`./tools/validate.sh` 跑全部检查 |

## 致谢与许可

- 基于 [FoloToy AI Passport](https://gitee.com/FoloToy/ai-passport) 的 BSP 与工程（MIT License，见 [LICENSE](LICENSE)）。上游开发规范见 [AGENTS.md](AGENTS.md) 和 [docs/README.md](docs/README.md)。
- 武器模拟器应用、导入工具与音效合成：INLEI。
- 像素图是根据第三方产品照片重绘的，仅用于个人兴趣项目。如果你是相关图片的权利人并希望移除，请提 issue。
