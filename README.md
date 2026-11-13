# Apocalypse

塞尔达 I 风格的俯视角生存游戏。C++20 + SFML 3,中文/英文双语 UI,
800×800 逻辑视图,昼夜循环 + 拾取 + 合成 + 存档槽位。

代码注释是英文的;文档(这个文件、`tools/README.md`)是中文。
界面文案两边都有,由 `APOC_LANG` / 游戏内菜单切换。

---

## 快速开始

```bash
cmake -S . -B build
cmake --build build -j"$(nproc)"
cd build && ./Apocalypse
```

一条命令跑完构建 + 全部门禁:

```bash
tools/check.sh
```

## 依赖

| 依赖 | 版本 | 说明 |
|---|---|---|
| CMake | ≥ 3.20 | |
| C++ 编译器 | C++20 | GCC / Clang,项目按 `-Wall -Wextra -Wpedantic` 零警告维护 |
| **SFML** | **3.x** | 必须 3,不是 2.x;需要 Graphics + Audio 两个组件 |
| Python 3 | 可选 | 只有 `font` / `lint` / `art` 三个门需要,缺了就 SKIP |
| `uv` | 可选 | 有它时上面前会自动拉取 fontTools / ruff / Pillow |

SFML 3 的获取方式(任选):

```bash
# 发行版包(Arch 的 sfml 已是 3.x)
sudo pacman -S sfml

# 或者官方预编译包(注意:它的音频库绑定特定 soname,与系统 FLAC 对不上时会链接失败)
curl -LO https://github.com/SFML/SFML/releases/download/3.1.0/SFML-3.1.0-linux-gcc-64-bit.tar.gz
tar xzf SFML-3.1.0-linux-gcc-64-bit.tar.gz
cmake -S . -B build -DCMAKE_PREFIX_PATH="$PWD/SFML-3.1.0"

# 或者源码构建(CI 就是这么做的,最不容易踩 soname 坑)
cmake -S <sfml-src> -B sfml-build -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_INSTALL_PREFIX="$PWD/.sfml" -DBUILD_SHARED_LIBS=ON && \
  cmake --build sfml-build -j"$(nproc)" && cmake --install sfml-build
cmake -S . -B build -DCMAKE_PREFIX_PATH="$PWD/.sfml"
```

## 运行与清晰度

默认 800×800 窗口。**800×800 是逻辑坐标系,不是分辨率** —— 想更清晰就换更大的
framebuffer(逻辑视图、HUD 布局、碰撞盒都不变):

```bash
cd build
./Apocalypse                          # 默认 800×800(与既有截图基线逐字节一致)
APOC_WIN_SCALE=2  ./Apocalypse         # 1600×1600,字体/图标明显更清晰
APOC_FULLSCREEN=1 ./Apocalypse         # 铺满桌面,800² 视图居中加黑边
APOC_TEXT_DENSITY=2 ./Apocalypse       # 手动钉死字形栅格密度(默认跟随窗口比例)

**胜利条件**: 活到第 **50 天**,游戏正常结束,弹出结局画面。之后**任意键**开始新游戏,ESC 回主菜单。天数显示在 HUD 左上角(`第 N 天` / `Day N`)。一个完整昼夜是 **8 分钟**(白天 5 分钟、夜晚 3 分钟),所以 50 天是一整场长局,不是挂机等待。

**饥饿与口渴**: 两条都是"行动消耗→吃喝补满"的计量,不随时间自己掉。疾跑同时消耗两者(每米 0.1 疲劳;每攒满 4 点先扣隐藏的饱和、再扣 1 格),所以饥饿 ≤6 时无法冲刺,回血需要饥饿 ≥18。**口渴见底同样会掉血**——每 4 秒 1 HP,停在 1 HP,和饿死一样不会单独致死;水因此不是装饰品,跑长途之前先看一眼那条蓝色的条。

**箱子**: 世界里的战利品装在**木箱**里(只有敌人掉落还会留在地上)。走近按 **E** 打开**容器界面**——Minecraft 式布局:**上半是箱子的 36 格,下半是你自己的 36 格**。

**夜晚掉落**: 白天打死僵尸的掉落和以前完全一样(3/4 概率,面包/水/罐头)。**天黑之后每具尸体都掉,掉的是一样合成材料**(布 / 木板 / 金属零件 / 酒精 / 草药——正好是全部配方消耗的那五样)。所以循环是:**白天搜刮是为了吃饱,夜里打架是为了攒绷带、火把、长矛的原料**。夜里出击才值得冒险;同一只僵尸的掉落由 id 决定,白天夜里各取一列,不会因为反复击杀而变。

**火把是有代价的**: 光池是唯一能"看见"的信息,现在它在**夜里让所有移动的僵尸走得更快**(追击和游荡都算,`TORCH_NIGHT_SPEED_MULT` ×1.10,午夜叠加,黄昏时为 0、白天恒为 1)。想把追兵甩掉就熄掉它(换到别的快捷栏格,或等它烧完);极限情况(危险区加成拉满 + 点着 + 午夜)仍然慢于冲刺,所以不会出现跑不掉的死局。**火把不会把远处的僵尸叫醒**——唤醒规则只有"进房间"这一条(自测钉着不变式),光无法在不破坏它的前提下生效。

- **左键**:手上没东西 → 拿起整堆;手上有东西 → 放下 / 合并(最多 64)/ 换位
- **右键**:手上没东西 → 拿**一半**(向上取整);手上有东西 → 放**一个**
- 拿在手上的那摞**跟着鼠标走**,可以在箱子与背包之间自由移动
- **快速双击**同一格(0.4 秒内两次左键)= 把该物品**散落的各摞聚拢到手上**,直到 64 个满堆为止(箱子与背包两侧一起收);武器不参与(耐久属于单个实例),烧过的火把也不会借机"翻新"
- 点界面空白处 = 把手上的东西**丢在地上**(变成可捡起的掉落物)
- 武器永不合并(耐久属于单个实例),换位时耐久原样保留
- 箱子取空**不会**自动关闭(你可能正要把东西放进去);**Esc** 关闭,手上的东西会自动收回或丢在地上,不会凭空消失

**建筑**: 空地上散布着可进入的房屋(约每 4 个房间一栋,出生房间除外)。走近按 **E 进入**,里面是**一整屏的完整地图**:外墙 + 内隔断 + 1~3 个可搜的箱子,出口在下方门口。

- 建筑本身是**实体**,和箱子一样不能穿过;碰撞只挡"往里走",已经在里面时能正常走出去
- 内部**没有僵尸也没有 NPC**——进屋是安全的,专心搜刮
- 出口在屋子下沿的门洞,站上去会显示「按 E 离开」
- **搜刮状态会记住**:箱子搬空的建筑不会在你再进去时重新长出战利品
- 存档里只记录"哪些建筑已搜空";房屋本身每次都由同一个种子重新生成,所以每一局的地图完全一致
- 在屋内保存会把你记在**屋外门口**,读档后站在房子前面(室内坐标不属于世界地图)

**箱子与 NPC 是实体,不能穿过**:走近会被挡住(贴边可以)。碰撞只挡"往里走"——如果因为读档等原因你已经在里面,可以正常走出去,不会被卡死。

**背包**: 9 格快捷栏 + **27 格背包**(共 36 格)。按 **0** 打开,和箱子是**同一套拖拽操作**:左键取放整堆、右键取半/放一个,手上的那摞跟着鼠标;**快速双击**同一格还会把散落的同种物品聚拢到手上(与箱子同理)。**只有快捷栏(最后一行)里的物品能使用/挥砍**——背包里的武器要先跟快捷栏换位才能用,这是刻意的。

**鼠标**: 几乎全部 UI 都是"悬停高亮、点一下执行",**没有键盘光标**——主菜单、暂停菜单、容器界面、背包、合成面板、存档浏览器、确认框都是。

**键盘**(与 HUD 底部提示一致):**WASD / 方向键** 移动,**Ctrl** 疾跑(饥饿 ≤6 时不可用),**空格** 挥砍,`E` 拾取/使用/交互,`C` 合成,`0` 背包,`1..9` 快捷栏,`Esc` 返回,`M` 静音;调试局里额外有 `F1` 调试面板。

**按任意键继续**: 开场叙事、幸存者对话、死亡与胜利界面都是**任意键**推进(不只是 Enter);`Esc` 在叙事里是跳过、在其他界面是返回。

**NPC(幸存者)**: 世界里有 **5 种** NPC —— 老定居者、流浪商人、流浪医生、幸存者守卫、旧图书馆员。他们只出现在**安全区**(避难中心/荒废农田/霓虹夜市/末日圣所),不会移动、不参与战斗、不掉落物品。走近后按 **E** 交谈,对话按**任意键**逐条推进,讲到**最后一条再按任意键就结束**(不会回绕),**ESC** 随时关闭。生成是确定性的:每局同样的房间里有同样的幸存者。
```

窗口本身可缩放/全屏;缩放时场景渲染目标会按设备像素重建,不重采样。

## 测试

12 个门禁,全部走同一套退出码约定:

| 退出码 | 含义 |
|---|---|
| `0` | 跑完了,通过 |
| `1` | 跑完了,**真的**有问题 |
| `77` | **没跑成**(CTest `SKIP_RETURN_CODE`):缺依赖或缺显示器 |

`77` 既不算通过也不算失败 —— 没跑成的检查不会伪装成 pass。

| 门禁 | 内容 | 需要 |
|---|---|---|
| `save` `slots` `audio` `collision` `night` `items` `torch` `debug` `render` | 9 个 `APOC_*` 自测(游戏内逻辑级) | **显示器** |
| `font` | UI 字面量在字体里都有字形 | fontTools |
| `lint` | `tools/*.py` 按 `tools/ruff.toml` | ruff |
| `art` | 物品图标与世界精灵:分辨率/抗锯齿/不裁切/不重样 | Pillow |

```bash
cd build && ctest --output-on-failure
cd build && ctest -R render          # 单个
tools/check.sh                        # 全部 + 构建 + cmake-lint,并明确列出哪些跳过
```

⚠️ **9 个 `APOC_*` 自测需要真实的 X 显示**。无显示环境(容器/CI)会 SKIP,
这是设计好的行为。CI 里反过来把"跳过"判为失败(见下)。

## 目录结构

```
src/            全部 C++ 源码(38 个 TU,按职责拆)
  game.cpp            ctor / run() 主循环 / startRun
  game_input.cpp      事件与按键
  game_update.cpp     每帧更新
  game_render.cpp     世界绘制
  game_world_night.cpp 昼夜、场景 RT、灯笼、renderGameAndPause
  game_ui.cpp         菜单 / 存档浏览器 / 确认框 / 拖拽点击判定
  game_craft.cpp      合成面板 / 箱子背包生命周期 / 双击收集 / 调试面板
  game_buildings.cpp  建筑:进入/离开 / 内墙 / 室内战利品
  game_fx.cpp         攻击特效
  game_save.cpp       SaveState ⇄ 运行时状态
  game_selftest*.cpp  8 个文件,9 个 APOC_* 自测(save/slots/audio/collision 共用 game_selftest.cpp)
  save.cpp            存档编解码      save_store.cpp  槽位文件管理
  items.cpp           物品表与规则     ui_hud.cpp      HUD 层
  world.cpp           房间与墙        district.cpp    街区效果
  enemy.cpp           僵尸 AI         survival.cpp    MC 饥饿/口渴/回血
  player.cpp          移动与碰撞      postfx.cpp      后处理 pass
  text_cache.hpp      字形缓存 + 栅格密度(清晰度的关键)
models/         贴图(玩家精灵、物品图标、特效)
fonts/          Noto Sans CJK SC(UI 字体,~16MB,完整字形)
sounds/         11 个音效
shaders/        postfx.frag(调色/夜晚/灯笼/颗粒,单 pass)
tools/          素材生成 + 校验脚本 → 见 tools/README.md
.github/        CI(12 个门禁)
```

运行时状态:**存档写在可执行文件旁边**(`build/saves/*.apoc`),已被 gitignore。

## 环境变量

### 测试钩子(在进入主循环前跑完,然后退出)

| 变量 | 作用 |
|---|---|
| `APOC_SAVE_TEST` `APOC_SLOTS_TEST` `APOC_AUDIO_TEST` `APOC_COLLISION_TEST` | 存档往返 / 槽位轮转 / 音频 / 接触战斗 |
| `APOC_NIGHT_TEST` `APOC_ITEMS_TEST` `APOC_TORCH_TEST` `APOC_DEBUG_TEST` | 昼夜耦合 / 物品与掉落 / 火把光池 / 调试面板 |
| `APOC_RENDER_TEST` | 字形密度契约(density 1 必须逐位不变) |
| `APOC_LOAD_TEST=<file.apoc>` | 跨构建读档(拿旧版本存档验新版本) |
| `APOC_SELFTEST` | 精灵几何自测(独立钩子,不在 ctest 里) |

### 截图 / 录帧

| 变量 | 作用 |
|---|---|
| `APOC_SHOTS=<dir>` | 把第 N 帧写成 PNG(配合 `tools/shoot.sh`) |
| `APOC_SHOTS_N=<n>` | 截第几帧(默认有校验,拒绝非法值) |
| `APOC_UI=browser\|load\|craft\|debug\|bag\|confirm` | 先打开该弹窗再截图 |
| `APOC_HURT` `APOC_SWING[=kill]` | 截图时强制受伤闪红 / 挥砍特效(后者可指定击杀) |
| `APOC_AUTOSTART=1` | 跳过主菜单直接开局(性能与截图用) |
| `APOC_TOD=<0..1>` | 固定时间点(0.5 = 正午) |
| `APOC_TORCH=1` | 开局即持有并选中火把 |
| `APOC_LANG=zh\|en` | UI 语言 |

### 其它

| 变量 | 作用 |
|---|---|
| `APOC_WIN_SCALE` / `APOC_FULLSCREEN` / `APOC_TEXT_DENSITY` | 分辨率与字形密度(见上文) |
| `APOC_NO_SHADER=1` | 强制走无着色器路径(A/B 验证用) |
| `APOC_PERF` | 打印分段性能(events/update/render/display) |
| `APOC_AUTOSAVE_SEC` | 自动存档间隔(秒) |

## 维护约定

- **提交**:英文 conventional commits,正文写"为什么",一个改动一个提交;
  解释踩过的坑。历史里到处是这种记录,是有意保留的。
- **拆分**:大 TU 按职责拆开;每次拆分都必须**行为零变化**,并用现有测试兜住。
- **契约用测试钉住**:任何"以后可能被改坏"的性质,写成 `APOC_*` 自测。
  宁可让门禁 SKIP,也不让它假装通过。
- **改渲染必须 A/B 逐像素验证**:纯路径(`APOC_NO_SHADER` / 菜单)要求逐字节
  一致;着色器路径有故意设计的动画 grain,要先量噪声底再判差异。
  配方见 `tools/README.md`。
- **中文文案**:改了 UI 字面量要跑 `font` 门,确认字体有对应字形。
- **别给"影响行为"的参数默认值**:`updateEnemies` 的 `night` 曾有默认
  `0.f`,而产品唯一调用点漏传了它 —— 整个夜间机制(加速 + 首击仁慈)在正式
  游戏里**从未生效**,而所有自测都显式传参,11 个门禁一直是绿的。
  单元测试看不见"调用点传了什么";去掉默认值让漏传变成**编译错误**,才是
  这类 bug 的真正防线。日间调用点必须显式写 `0.f, 1.f` 并说明理由。

## 静态分析

```bash
run-clang-tidy -p build -quiet src      # 读仓库根的 .clang-tidy
```

`.clang-tidy` 是**筛过的**规则集(路径敏感的 `clang-analyzer-*` + 少数指针/生命周期
规则),当前对 `src/` 输出**零告警**,所以任何新告警都值得看一眼。

第一次全量跑(LLVM 23,analyzer + bugprone + performance)是 519 条;triage 后
**没有真 bug**,全部归为噪声/误报/微优化,每一类排除的原因都写在 `.clang-tidy`
的注释里。想让分析重跑一遍不重复 triage,就从那个文件开始。

## CI

`.github/workflows/ci.yml`,两个 job:

- `gates`(秒级):font + lint + art,不需要 SFML / CMake / 显示器;
- `test`:源码构建 SFML 3 → 构建游戏 → `xvfb-run` 下跑全部 12 个门禁。

**CI 里"跳过"判为失败**:没有任何东西是故意缺的,所以绿得毫无内容的 run
就是假通过。

> 本仓库目前**没有配置 git remote**,workflow 在推送到 GitHub 之后才会触发。
