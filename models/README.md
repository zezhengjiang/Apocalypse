# Player Movement Model Group

包含四个朝向、每个朝向三帧的玩家移动模型，共 12 个 Excalidraw Markdown 文件。

| 朝向 | 待机 | 左脚领先 | 右脚领先 |
|---|---|---|---|
| 朝前 | face_forward_idle.md | face_forward_step_left.md | face_forward_step_right.md |
| 朝后 | face_backward_idle.md | face_backward_step_left.md | face_backward_step_right.md |
| 朝左 | face_left_idle.md | face_left_step_left.md | face_left_step_right.md |
| 朝右 | face_right_idle.md | face_right_step_left.md | face_right_step_right.md |

播放建议：待机帧用于静止状态；移动时在 step_left 与 step_right 之间交替播放。所有帧保持原模型的 170×170 头部、配色和 Excalidraw compressed-json 格式。
