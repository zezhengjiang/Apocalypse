# tools/

素材生成 / 校验脚本。**全部以仓库根目录为基准解析路径**(脚本内部
`ROOT = 仓库根`),所以从任意工作目录运行都可以;产物写回仓库里的
既有素材目录,不写 `build/`(`build/` 里的是 CMake 的 `copy_assets`
从这些目录同步过去的拷贝)。

| 脚本 | 用途 | 输出位置 | 依赖 |
|---|---|---|---|
| `generate_effects.py` | 生成攻击特效贴图:4 方向刀光、命中爆裂、火花(固定种子,纯数学,重复运行字节一致) | `models/effects/*.png` | Pillow |
| `generate_placeholders.py` | 生成 12 张玩家移动占位动画帧;**默认跳过已存在的帧**,`--force` 才覆盖 | `models/player_movement/player/*.png` | 无 |
| `generate_sfx.py` | 生成 11 个音效 wav(固定种子,字节一致) | `sounds/*.wav` | 无(标准库 `wave`) |
| `generate_item_placeholders.py` | 生成尚无正式美术的物品图标占位图(材料/武器/成品共 11 个);**默认跳过已存在的文件**,`--force` 才覆盖 | `models/things/<TypeName>.png` | 无(纯标准库) |
| `probe_uv.cpp` | 一次性坐标约定探针(测 gl_TexCoord[0].y 的上下方向,防 postfx 翻转类 bug 回归;需显示器) | 控制台判决 | g++ 一行(文件头) |
| `gen_steps.py` | 由 `models/player/face_{forward,backward,left,right}.png` 派生走路帧(step_left / step_right) | `models/player_movement/player/*.png` | 无(标准库 zlib) |
| `check_font_coverage.py` | 审计 `src/*.cpp|hpp` 里所有字符串字面量在 UI 字体中是否有字形;缺字形退出码 1(已注册为 CTest `font`) | 无(只读;打印报告) | fontTools |
| `shoot.sh` | 确定性截一帧游戏截图(APOC_* 环境变量驱动),并留档出生存档 | `<outdir>/frame_*.png` + `<outdir>.slot.apoc` | 可用显示器 |
| `png_diff.py` | 逐像素比对两张截图:字节一致 / 差异像素数 / 最大、平均通道差 | 无(打印报告) | Pillow |

## 运行方式

```bash
# 从仓库根(推荐;其他 CWD 也行,ROOT 自动解析):
python3 tools/generate_effects.py
python3 tools/generate_sfx.py
python3 tools/generate_placeholders.py      # 已存在帧 → Skipped
python3 tools/generate_placeholders.py --force   # 显式覆盖(先备份!)
python3 tools/generate_item_placeholders.py     # 物品图标占位(缺的才写)
python3 tools/gen_steps.py
python3 tools/check_font_coverage.py        # 缺字形 → exit 1

# 需要 Pillow / fontTools 时:
uv run --with pillow python3 tools/generate_effects.py
uv run --with pillow python3 tools/png_diff.py a.png b.png
uv run --with fonttools python3 tools/check_font_coverage.py
```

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
