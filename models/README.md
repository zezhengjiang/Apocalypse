# Player Movement Model Group

包含四个朝向、每个朝向三帧的玩家移动模型，共 12 个 Excalidraw Markdown 文件。

| 朝向 | 待机 | 左脚领先 | 右脚领先 |
|---|---|---|---|
| 朝前 | face_forward_idle.md | face_forward_step_left.md | face_forward_step_right.md |
| 朝后 | face_backward_idle.md | face_backward_step_left.md | face_backward_step_right.md |
| 朝左 | face_left_idle.md | face_left_step_left.md | face_left_step_right.md |
| 朝右 | face_right_idle.md | face_right_step_left.md | face_right_step_right.md |

播放建议：待机帧用于静止状态；移动时在 step_left 与 step_right 之间交替播放。所有帧保持原模型的 170×170 头部、配色和 Excalidraw compressed-json 格式。

## npc/ — 幸存者精灵

5 张站立精灵,每种 NPC 一张(顺序必须与 `items.cpp` 的 `kNPCDialogue` 一致):

| 文件 | 角色 | id |
|---|---|---|
| `settler.png` | 老定居者 | 0 |
| `trader.png` | 流浪商人 | 1 |
| `medic.png` | 流浪医生 | 2 |
| `guard.png` | 幸存者守卫 | 3 |
| `librarian.png` | 旧图书馆员 | 4 |

**锚点契约(改图必读)**:画布固定 **190×307**(与 `player/face_*.png` 同尺寸),
**脚必须踩在底边**(bottom edge),水平居中。渲染器按 `SPRITE_PX=72` 的高度等比缩放,
并把"脚"对齐到脚下的 26px 交互格底边——所以底边留白 1px,人物就会浮起来。

原始 AI 图(1536×2304、白底、不贴底)不要直接放进仓库:用
`tools/prepare_npc_sprites.py` 做标准化(剥白底 → 裁切 → 等比缩放 → 对齐),
CTest `art` 会检查尺寸、透明度和这条锚点。

## chests/ — 箱子

| 文件 | 状态 | 说明 |
|---|---|---|
| `chest_closed.png` | 有物品 | 128×128,RGBA,填满宽度,贴底 |
| `chest_open.png` | 空箱 | 同上,盖子掀开 |

箱内为空时自动切到 open 帧。图缺失或加载失败会回落到原来的程序化方块画法,不会崩。
