# 历史活动协议索引

这是一份源码考古索引，不是当前在线活动列表或接入计划。由原五篇零散活动分析合并，删除了已失效的 C++ 落点、旧 UI 命令和“最新/已接入”描述。仅保留重新核验所需线索，不再复制冗余备份。

## 使用边界

- 历史索引 XML 包含已下线条目；是否仍开放必须按当期 UI 壳入口核对。
- 当前本机支持集合以 [活动目录](../src/hook/latest_activity_catalog.cpp) 和 [小游戏入口](../include/activities/activity_minigames.h) 为准；不得仅凭本文恢复按钮或自动流程。
- 下表仅保留旧分析中的定位线索；重新接入时须回到 AS3 控制器和 DTO 逐字段核验，不将摘要当作完整报文定义。
- 扫荡资格是服务端历史满分（或经证实的今日成功标志），不是“最高分大于零”；`sweep_info` 只是奖励预览，不能探测初始扫荡资格。扫荡次数、错误码和结算字段均按具体 AS3，禁止跨活动类推。

## 源码定位线索

以下五项历史上共用请求/响应族 `1185429 / 1316501`，Params 为活动 ID，Body 为操作 UTF 字符串后跟各自字段。

| ID / 名称 | 缓存 SWF / AS3 目录名 | 关键定位 |
|---|---|---|
| 641 清除煞气 | Active20141106Shaqi | `model/ShaqiModel`、`control/GameControl`；open_ui/start_game/end_game；历史源码 MAX_SCORE=1800 |
| 666 天之骄子的特训 | Active20140515KongKong | `model/KongKongModel`、`view/GameMain`；本地累计 medalCount 和 isPass；bestFlag 是标志而非分数 |
| 684 土幻的曙光 | Activity20141023EarthMagicDawn | `model/ActiveModel`、`control/ActiveControl`；open_ui 含 maxScore，end_game/sweep 有不同结算字段 |
| 717 驱赶毒蚊 | BanishMosquito | `ac2025.BanishMosquito.data.MosquitoModel`；isSweep 标志、rewardCount 与奖励数组，无 checkCode 结算 |
| 805 守护梦境 | Activity20140213Lele | `model/KBLeleModel`、`control/KBLeleControl`；game_info 含 historyBestScore，历史 max_score=350 |

## 历史校验公式（重新接入时核验）

- 641：`userId % 10000 * 2 + score * checkCode + 7`。
- 666：`serverCheckCode & (userId % serverCheckCode)`；重新实现时先确认非零除数及真实消费者。
- 684/805 的结算参数必须重新阅读对应控制器与结果 DTO，本页不复写未经本轮逐式核验的旧校验摘要。

这些公式不代表服务端仍接受该活动，也不能据此推导新的自动化步骤或结算计数。日期化周活动研究资料保留为本地缓存；当前支持集合以当期入口与源码目录为准。
