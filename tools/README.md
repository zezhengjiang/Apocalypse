# tools/

素材生成 / 校验脚本。**全部以仓库根目录为基准解析路径**(脚本内部
`ROOT = 仓库根`),所以从任意工作目录运行都可以;产物写回仓库里的
既有素材目录,不写 `build/`(`build/` 里的是 CMake 的 `copy_assets`
从这些目录同步过去的拷贝)。

| 脚本 | 用途 | 输出位置 | 依赖 |
|---|---|---|---|
| `generate_effects.py` | 生成攻击特效贴图:4 方向刀光、命中爆裂、火花(固定种子,纯数学,重复运行字节一致) | `models/effects/*.png` | Pillow |
| `generate_placeholders.py` | 生成 12 张玩家移动占位动画帧;**默认跳过已存在的帧**,`--force` 才覆盖 | `models/player_movement/player/*.png` | 无 |
| `generate_sfx.py` | 生成 12 个音效 + 2 段昼夜环境音 wav(固定种子,字节一致) | `sounds/*.wav` | 无(标准库 `wave`) |
| `generate_item_placeholders.py` | 生成尚无正式美术的物品图标占位图(材料/武器/成品/草药/绳索线共 14 个),**128×128(画的时候按 4× 授权)**,SDF + 覆盖率抗锯齿,带描边/渐变/高光;**默认跳过已存在的文件**,`--force` 才覆盖 | `models/things/<TypeName>.png` | 无(纯标准库) |
| `verify_art.py` | 审计**全部美术资产**:物品图标(分辨率/抗锯齿/不裁切/不重样)+ 世界精灵(NPC 必须 190×307 且**脚贴底边**、箱子 128×128 且贴底、透明背景)(已注册为 CTest `art`) | 无(只读;打印报告) | Pillow |
| `prepare_npc_sprites.py` | 把 AI 出的原始角色图(白底、1536×2304、人物不贴底)**标准化**成游戏精灵:剥白底(四角 flood fill)→ 裁到内容 → 等比缩放 → 190×307、脚贴底、水平居中 | `models/npc/*.png` | Pillow |
| `probe_uv.cpp` | 一次性坐标约定探针(测 gl_TexCoord[0].y 的上下方向,防 postfx 翻转类 bug 回归;需显示器) | 控制台判决 | g++ 一行(文件头) |
| `probe_day_string.cpp` | 一次性探针:证明 `ui_hud.cpp` 里 day 字符串的 snprintf 从嵌套三元拆成 if/else 后**逐字节一致**(148 个「天数×兽潮×语言」组合穷举,`WIN_DAYS` 直接 include 自 `config.hpp` 不会漂移;默认截图只到第 1 天,覆盖不到被改的达成日分支) | 控制台判决 | g++ 一行(文件头) |
| `gen_steps.py` | 由 `models/player/face_{forward,backward,left,right}.png` 派生走路帧(step_left / step_right) | `models/player_movement/player/*.png` | 无(标准库 zlib) |
| `check_font_coverage.py` | 审计 `src/*.cpp|hpp` 里所有字符串字面量在 UI 字体中是否有字形;缺字形退出码 1(已注册为 CTest `font`) | 无(只读;打印报告) | fontTools |
| `lint_python.py` | 按 `tools/ruff.toml` 检查 `tools/*.py`(已注册为 CTest `lint`) | 无(只读;打印报告) | ruff |
| `ruff.toml` | 上面那个 lint 的**规则契约**(不是脚本):固定 ruff 版本漂移下的规则集 | — | — |
| `shoot.sh` | 确定性截一帧游戏截图(APOC_* 环境变量驱动),并留档出生存档 | `<outdir>/frame_*.png` + `<outdir>.slot.apoc` | 可用显示器 |
| `png_diff.py` | 逐像素比对两张截图:字节一致 / 差异像素数 / 最大、平均通道差 | 无(打印报告) | Pillow |
| `check.sh` | 一条命令:configure + build + 全部 12 个门禁 + `cmake-lint`,并**点名列出哪些 SKIP 了**(跳过的检查不算通过) | 无 | bash、cmake |
| `make_portable.py` | 打**免安装发布包**(三平台):Linux 按 `ldd` 收集非系统运行库到 `lib/` + `run.sh`;Windows 按 `ntldd -R` 把 DLL 平铺在 exe 旁(应用目录优先加载,双击即玩)+ `run.bat`;macOS 按 `otool -L` 走 dyld 闭包、`install_name_tool` 改写到 `@executable_path/lib` + ad-hoc 签名;三平台都拷素材、把 UI 字体子集化(复用 `check_font_coverage.py` 的扫描器,裁完逐字形复验)、生成 `README.txt`,最后打 tar.gz(Linux)/ zip(Win/mac) | `dist/<name>/` + 压缩包 | fontTools(可自动经 uv 拉取)、ntldd(Windows)、otool/install_name_tool/codesign(macOS) |
| `build_release.sh` | 在**老 glibc 基础镜像里**编 SFML + 游戏 + 调 `make_portable.py`(本机编会绑死本机 glibc,见「给别人玩」) | `dist/` | 容器内的 build-essential/cmake/git |
| `verify_portable.sh` | 在**没装 SFML 的干净容器**里按玩家的方式验 tarball:结构 → 裸二进制 exit 77 → `run.sh` → Xvfb 起游戏(字体/物品贴图/shader/存档)+ `README.txt` 版本行与包内引用不许悬空(release.yml 的 verify 步骤就是调它;**故意是独立文件**:它曾内联在 workflow 的单引号字符串里,注释里一个 `runner's` 撇号把字符串提前闭合,容器跑前半、宿主跑后半) | 无(断言失败 → exit 1) | podman 或 docker(`APOC_RUNTIME=` 可钉死) |
| `in_old_image.sh` | 上面那个脚本的容器入口:自动选 podman/docker(`APOC_RUNTIME=` 可钉死),挂载仓库到 `/repo`,并**显式转发** `build_release.sh` 的 env 开关(`PKG_NAME` 等——容器默认不继承宿主环境,不转发的话 release.yml 钉的包名会死在边界上) | 无 | podman 或 docker |

## 运行方式

```bash
# 构建 + 全部门禁(推荐;会明确列出哪些 SKIP 了):
tools/check.sh
tools/check.sh -R render            # 只跑匹配的测试(参数转发给 ctest)

# 从仓库根跑单个脚本(其他 CWD 也行,ROOT 自动解析):
python3 tools/generate_effects.py
python3 tools/generate_sfx.py
python3 tools/generate_placeholders.py      # 已存在帧 → Skipped
python3 tools/generate_placeholders.py --force   # 显式覆盖(先备份!)
python3 tools/generate_item_placeholders.py     # 物品图标占位(缺的才写)
python3 tools/gen_steps.py
python3 tools/check_font_coverage.py        # 缺字形 → exit 1
python3 tools/lint_python.py                # lint 不干净 → exit 1
python3 tools/verify_art.py                 # 美术资产不合格 → exit 1
uv run --with pillow python3 tools/prepare_npc_sprites.py   # --src DIR 指定原图目录

# 需要 Pillow / fontTools / ruff 时:
uv run --with pillow python3 tools/generate_effects.py
uv run --with pillow python3 tools/png_diff.py a.png b.png
uv run --with fonttools python3 tools/check_font_coverage.py
uv run --with ruff ruff check tools/ --config tools/ruff.toml

# 发布免安装包(在 ubuntu:22.04 容器里编,产物落 dist/):
tools/in_old_image.sh ubuntu:22.04 tools/build_release.sh dist
```

## 门禁的退出码约定(0 / 1 / 77)

`check_font_coverage.py` 与 `lint_python.py` 是**门禁**,不是普通脚本,两个都遵守
同一套约定:

| 退出码 | 含义 |
|---|---|
| `0` | 检查跑完了,通过 |
| `1` | 检查跑完了,**真的**有问题(缺字形 / lint 命中) |
| `77` | **没跑成**(CTest 的 `SKIP_RETURN_CODE`):本机没有 fontTools/ruff,或者 `uv` 装了但跑不起来 |

关键区别:`77` 不是"通过",也不是"失败"。**没跑成的检查既不算 pass 也不算 fail**
——不然离线机器/只读 `~/.cache/uv` 会报一个跟本仓库代码无关的红灯。
(历史 bug:`check_font_coverage.py` 曾把 `uv` 的退出码 2 原样透传,于是
`ctest` 在一个检查根本没跑的环境里报 `font` **Failed**。)

## 清晰度 / 分辨率(为什么以前"糊得像马赛克")

游戏的坐标系是 **800×800 逻辑视图**,但那只是坐标系,不是分辨率——真正的
像素是窗口拿到的 framebuffer。窗口默认开 **800×800**,于是:

- 在大屏 / HiDPI(尤其 XWayland 分数缩放)上,要么是小小一个方块,要么被
  合成器放大——**这就是"马赛克"**,而且渲染层无论怎么调过滤都救不回来,
  因为那些细节压根没被渲染出来。

已做的修正(默认行为**不变**,`ctest` 与 A/B 截图的逐字节判据不受影响):

- **字体过滤改成 smooth**:原生 1:1 下 smooth 开/关本来就是逐字节一致的
  (作者量过:0 个像素差),所以这个改动不会动默认路径;但窗口一旦不是
  800×800,字形图集就被放大,原来的 `setSmooth(false)` 会把每个 texel
  放大成硬方块(文字马赛克)。现在是线性过滤。
- **字形按真实像素密度栅格化**(`text_cache.hpp` 的 `textRasterDensity()`):
  按 framebuffer 密度栅格化,再按 `1/density` 缩回去画,逻辑排版完全不变,
  但背后有更多 texel,放大不再糊。**density==1 时是精确 no-op**
  (默认 800×800 就是这种情况,已用算式验证:栅格尺寸、缩放、bounds 全部不变)。

想更清晰(可选,显式开):

```bash
APOC_WIN_SCALE=2  ./build/Apocalypse    # 1600×1600 framebuffer(2 设备像素/逻辑像素)
APOC_FULLSCREEN=1 ./build/Apocalypse    # 铺满桌面,fitView 给 800² 视图加黑边
APOC_TEXT_DENSITY=2 ./build/Apocalypse  # 手动钉死字形栅格密度
```

窗口本身可缩放/全屏(已有 `Resized → fitView`),缩放时 `ensureSceneRT()` 会把
场景 RT 重新按设备像素尺寸建,场景始终 1:1 合成、不重采样。

⚠️ **A/B 截图必须钉住窗口尺寸**:`APOC_WIN_SCALE` / `APOC_FULLSCREEN` 会改变
framebuffer 尺寸,进而让每一帧都不同(这正是它们的作用)。跑
tools/README.md 的逐字节配方时**两边要用同一个(默认)尺寸**,否则得到的
是全画面差异,而不是回归差异。

### 还没做的(真正的天花板:素材)

渲染层改完仍然有一个硬上限——**素材本身**:

- `models/things/` 里 **18 个图标有 14 个是程序化占位图**
  (`tools/generate_item_placeholders.py` 生成),只有 Bread / CannedFood /
  Medkit / Water 是 330–350px 的正式美术。
  **这些占位图现在是 128×128 授权的**(以前是 32×32)。改的原因不是"越大越好",
  而是 32 恰好等于 hotbar 内区(44 − 6×2),在默认窗口下是对的,却经不起
  `APOC_WIN_SCALE` / 全屏:那时 32 个 texel 被放大到 64→128 设备像素,而玩家
  贴图(190×308 源)照样清晰,图标就成了新的糊点。128 是 4×,正好是字形
  密度那条链路支持的上限,所以是被用满的分辨率。
  形状用 SDF + 1px 覆盖率抗锯齿重新画过(圆角、描边、竖向渐变、左上高光),
  `Herb` / `Poultice` / `IronPipe` 也从"跟别人共用方块"变成了各自的轮廓。
- 玩家精灵是 Excalidraw 草图风格导出(190×308),朝 45×72 逻辑像素画,
  有 mipmap + 线性过滤,采样是够的,但**画风本身**就是手绘草图。

也就是说:分辨率问题能靠上面的代码修正解决,"不够好看"要靠真素材。
`generate_*` 那几个脚本就是替换它们的入口。

⚠️ 占位图从 32 变 128 之后,**物品贴图的 mipmap 成了必需项**
(`game_assets.cpp` 的 `loadItemArt`,和玩家/特效贴图同一处理):128→32 是 4:1
缩小,只靠双线性会只采 16 个 texel 里的 4 个,图标在地板上会抖、会闪。

### 清晰度契约的回归测试(CTest `render` / `APOC_RENDER_TEST=1`)

`src/game_selftest_render.cpp` 把上面几条**不变量**钉住了(audit 风格:一个
断言一处契约),因为它管的是像素而开发沙箱没有显示器:

1. **density==1 必须与改动前逐字节一致**——默认 800×800 就是这条路径,
   绝不能因为这次改动让 A/B 截图基线失效;
2. density 2/4 真的把字形栅格化成 2×/4× 的 texel(去糊的机制本身);
3. 报给调用方的 bounds 始终是**逻辑像素**,与 density 无关(居中排版不漂);
4. density 负值/离谱值会被夹住,永远不会造出 0px 字形。

装了字体后它作为 CTest `render` 跑;没有显示器/字体时按惯例 SKIP(77),
不会假装通过。**注意**:本仓库的自测都需要一个可用显示器,CI/沙箱里会
SKIP——所以上面这几条请在你自己机器上跑一遍确认。

## 行为一致性 A/B 验证配方(重构 / 改渲染前后各跑一次)

用固定 `APOC_TOD` 与 `APOC_AUTOSTART` 截图,再逐像素比对。**着色器路径有
故意设计的动画 grain(`fract(uTime)`,±1.3/255),同一二进制跑两遍也不
逐字节一致——所以要先量"噪声底",再判差异是否落在噪声底内;纯路径
(`APOC_NO_SHADER` / 菜单)必须逐字节一致。** 另比对确定性出生存档
(文件名含墙钟 epoch,比**内容**不比名字)。

```bash
# 1) 先拿基线(旧二进制)噪声底:跑两遍着色器路径
tools/shoot.sh build/Apocalypse /tmp/base1 APOC_AUTOSTART=1 APOC_TOD=0.5
tools/shoot.sh build/Apocalypse /tmp/base2 APOC_AUTOSTART=1 APOC_TOD=0.5
python3 tools/png_diff.py /tmp/base1/frame_90_on.png /tmp/base2/frame_90_on.png
#   → 打印的就是着色器路径的"噪声底"(max delta / mean-over-diff)

# 2) 纯路径:新旧必须 BYTE-IDENTICAL(硬判据,exit 0)
tools/shoot.sh <旧二进制> /tmp/old_off APOC_AUTOSTART=1 APOC_TOD=0.5 APOC_NO_SHADER=1
tools/shoot.sh <新二进制> /tmp/new_off APOC_AUTOSTART=1 APOC_TOD=0.5 APOC_NO_SHADER=1
python3 tools/png_diff.py /tmp/old_off/frame_90_on.png /tmp/new_off/frame_90_on.png   # exit 0

# 3) 着色器路径:_off 孪生逐字节一致;_on 差异必须 ≤ 步骤 1 的噪声底
python3 tools/png_diff.py /tmp/old/frame_90_off.png /tmp/new/frame_90_off.png          # exit 0
python3 tools/png_diff.py /tmp/old/frame_90_on.png  /tmp/new/frame_90_on.png           # ≤ noise floor

# 4) 确定性出生存档:字节一致(内容,非文件名)
cmp /tmp/old.slot.apoc /tmp/new.slot.apoc && echo BYTE-IDENTICAL
```

**陷阱(踩过)**:必须等上一个游戏窗口**完全关闭**再开下一个,否则平铺
式 WM 会把窗口对半切(尺寸腰斩,两边不可比)——`shoot.sh` 已内置等待。

## CI(`.github/workflows/ci.yml`)

五个 job:`gates`、`test`(Linux)、`macos`×2(arm64 + Intel)、`windows`:

| job | 跑什么 | 需要 |
|---|---|---|
| `gates` | 直接跑 `check_font_coverage.py` + `lint_python.py`(不经 ctest,所以不需要 SFML/CMake) | 只有 Python |
| `test` | 从**源码**构建 SFML 3.1.0(带缓存)→ 构建游戏 → `xvfb-run` 下跑全部 12 个 ctest | SFML + Xvfb + Mesa llvmpipe |
| `macos` ×2 | 12 门(macOS 原生 GL)→ **打 zip → 解包审计 load commands(不许指回 `.ci-sfml`/Homebrew)→ 实跑包内二进制** | SFML 源码构建、`CMAKE_OSX_DEPLOYMENT_TARGET=13.0`、venv 里的 fonttools |
| `windows` | 12 门(UCRT64 + mesa)→ **打 zip → 断言平铺布局(无 `lib/`、无 mesa、有 `libstdc++-6.dll`)→ 只剩 System32 的干净 PATH 下实跑** | MSYS2 toolchain + ntldd + 7z |

打包在**每个 push**都做,不等 tag:12 门跑的都是**构建树**,构建机上
加载器什么都找得到(dyld 有 `.ci-sfml`、Windows 有 `/ucrt64/bin`),
打包回归对它们全盲——只有解包到别处的副本能识破。

三个刻意的设计:

1. **从源码构建 SFML,不用官方预编译包**。预编译的 `libsfml-audio.so`
   绑定特定 soname(要 `libFLAC.so.12`);源码构建链接 runner 自己的库,
   直接消掉一整类"直到链接期才暴露"的 ABI 失败。
2. **Xvfb + `LIBGL_ALWAYS_SOFTWARE=1`**:runner 没有 GPU,llvmpipe 提供
   SFML 3 需要的 GL 3.3+ 上下文,于是 9 个 `APOC_*` 自测**真的执行**,
   而不是走 `exit 77` 跳过。
3. **零跳过断言**:ctest 的输出用 `--output-junit` 落到 junit,最后一步
   检查有没有任何 `<skipped/>`;有就**判失败**并列出测试名。CI 里没有任何
   "故意跳过"的东西,所以一个绿得毫无内容的 run 就是假通过。
   (顺带一提:ctest 自己的 skip message 只是 `SKIP_RETURN_CODE=77`,
   不点名,所以解析器按 testcase 取名字。)

两个 Python 门在 CI 里用 `pip install fonttools ruff` 预装,所以它们**没有
机会**退化成 77 —— `77` 在这里被显式当作失败处理。

> remote 是 `git@github.com:zezhengjiang/Apocalypse.git`(SSH)。HTTPS 到
> github.com 实测丢包 33% 会 408,推大 pack 时用
> `GIT_SSH_COMMAND="ssh -o ServerAliveInterval=10"`。

## 发布(`.github/workflows/release.yml`)

打 `v*` tag 或手动 `workflow_dispatch` 触发,四个 job:

| job | 跑什么 | 关键点 |
|---|---|---|
| `test` | `uses:` **复用** ci.yml | 不复制一份,避免两处闸门漂移;顺带产出 Windows/macOS 包 |
| `package` | `in_old_image.sh ubuntu:22.04 build_release.sh` → 在**没装 SFML 的容器**里跑 tarball | 包名断言 + 两段运行断言,见下 |
| `release` | `gh release create` 挂 **tar.gz + 三个 zip**(三平台) | `pattern: portable-*` 汇总 ci.yml 和本文件的产物;只在 tag 上跑 |
| `verify` | 用 README 里的 `releases/latest/download/<name>` **把刚发布的资产拉回来**再验一遍 | Linux 走完整 `verify_portable.sh`,Win/mac 走布局断言;README 的下载命令由它兜底 |

验证是重点:打包脚本若按 `Path.resolve()` 后的文件名(而非 SONAME)拷库,
包在构建机上一切正常(系统库顶上),在玩家机器上全盘失效——**只有干净机器
能识破**,所以就在干净机器上跑。断言在 `tools/verify_portable.sh` 里(独立
文件,见表),各抓一类故障:

0. 宿主上先验**名字**(release.yml 的 assert 步骤):tarball 必须叫
   `Apocalypse-linux-x86_64.tar.gz`(**稳定名**——`releases/latest/download/`
   要永远解析到最新资产,名字里带版本/`<ref>` 会让 README 的链接在下个
   tag 发出的瞬间过期;版本仍在包内 README.txt 首行),且**恰好一个**、
   首条目是顶层
   目录(`tar xzf *.tar.gz` 匹配到两个文件时把第二个当成员过滤器,一个
   字节都不解;顶层目录缺失 + `--strip-components=1` 同样什么都不解——
   两种情况都只在很晚以后表现为一句光秃秃的 `No such file`);
1. 容器里 `README.txt` 首行不许是 `Apocalypse dev`,且它点名的
   `fonts/README.md`(许可、来源、为什么只有 0.3 MB)必须真在包里:
   收件人读到的文档不许撒谎、不许悬空;
2. 无显示器 → 必须 `exit 77` + `Cannot open a window`:能走到这行说明每个
   `.so` 都从 `lib/` 解析成功(否则 `error while loading shared libraries`
   死在 `main()` 之前);**裸二进制先于 `run.sh`**——`DT_RUNPATH` 不覆盖
   间接依赖(`libharfbuzz` 是 `libfreetype` 的依赖),这正是构建要
   `DT_RPATH` 的原因,而 `run.sh` 的 `LD_LIBRARY_PATH` 会把这个缺陷盖住;
3. Xvfb → 必须 `uiFontOk=1` + `[font] … ok` + `[itemtex] n/n` +
   `[shader] available=1` + `[autosave] ok`:证明子集字体、物品贴图、
   shader 真的从包里加载了,且存档能写在可执行文件旁边。

## 约定

- 生成物是**素材**,不是构建产物:改了脚本重跑即可,`copy_assets`
  (CMake custom target)会把 `models/ fonts/ sounds/ shaders/` 同步到
  可执行文件旁。`fonts/` 的同步**只有** `copy_assets` 这一条途径。
- ⚠️ `generate_placeholders.py` **只有传 `--force` 才覆盖**
  `models/player_movement/player/` 下的 12 帧(默认逐个 `Skipped`)。
  仓库里现存的 `face_*_idle.png` 与该脚本输出字节不同(2026-10-05
  核对过),默认运行不会动它们。
- 需要 UI 里新增中文/英文文案时,提交前跑
  `python3 tools/check_font_coverage.py` 确认字体覆盖(规则 4);
  装了 fontTools 后它也作为 CTest 的 `font` 测试。
- 改 `tools/*.py` 后跑 `python3 tools/lint_python.py`(CTest 的 `lint`)。
  规则集固定在 `tools/ruff.toml`,**故意不用 `ruff format`**:这些脚本的
  排版是手写的(像素画一行一个形状、`png_diff.py` 的 f-string 对齐续行),
  全量 reformat 只会把 7 个文件全部改一遍,收益为零。
  `E501/E701/E702/E731` 同理关掉——`rect(...); outline(...)` 这种一行两笔
  是刻意的。
- `CMakeLists.txt` 用 `cmake-lint` 把关,**不跑 `cmake-format`**:后者会把
  `add_executable()` 里手工对齐的 `# 注释` 列和所有注释块重排一遍
  (约 240 行纯格式 churn)。配置见仓库根的 `.cmake-format.yaml`。
