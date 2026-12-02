# 当前代码整改与维护记录

更新：2026-12-03。本文替换旧版长篇审计及其相互矛盾的“已完成/仍未处理”清单；历史问题与旧数量统计请从版本历史追溯，不再作为当前缺陷依据。此次只针对本轮审计列出的问题及修复关联路径，不宣称全项目无缺陷。

## 本轮整改

| 原问题 | 当前处理 | 实现位置 |
|---|---|---|
| 深挖 UTF 长度双推进，次数字段错位 | 统一 ReadString，完整消费次数/徽章/地图列表后才发布；坏包清等待但不写错误次数 | [深挖](../src/hook/dungeon_deepdig.cpp)、[读取器](../include/protocol/byte_reader.h) |
| 只等协议 waiter，业务次数仍是旧值 | 查询同时等待业务解析结果；失败和零次数不按默认次数开局；请求按 AS3 修正到配对的活动族；日常任务 CAS 去重，已确认会话在停止/异常时也单次清理 | [深挖](../src/hook/dungeon_deepdig.cpp)、[日常调用方](../src/hook/daily_activity.cpp) |
| 登录名称为空时 body[size] 未定义行为 | 有界读取成功登录的身份前缀，完整校验后才提交用户/会话/标题；不猜上下文条件尾部 | [登录解析](../src/hook/wpe_hook.cpp) |
| 收包线程创建失败静默丢业务包 | WPE 基础初始化和 Hook 共用就绪门槛；启用前预启动 worker，失败记录诊断并回滚；原生启动明确提示，不就绪时拒绝业务发包 | [Hook](../src/hook/wpe_hook.cpp)、[启动](../src/app/demo.cpp) |
| UI 根据中文关键词猜运行状态 | 显式 HorseProgressPhase，等待/停止/失败/空闲由 owner 传递；桥接统一字符串转义 | [赛马接口](../include/activities/horse_competition.h)、[UI 分派](../src/core/web_message_handler.cpp) |
| 通用场景发包寄居业务模块 | 进/退出场景迁入独立协议文件，业务只消费窄接口 | [场景协议](../src/protocol/scene_protocol.cpp) |
| 私有函数/锁与状态外泄 | 八个跳舞底层函数、玄塔锁/退出标记、采集状态收回文件内部；Hook 通过 owner 回调通知 | [跳舞](../src/hook/dance.cpp)、[玄塔](../src/hook/tower.cpp)、[采集](../src/hook/collect.cpp) |
| 封包 I/O 头混入窗口/业务状态 | 窗口声明归宿主、战斗声明归战斗头；源码/内部头直接包含职责头，不再隐式导入聚合入口 | [I/O](../include/hook/packet_io.h)、[宿主](../include/core/app_host.h)、[战斗](../include/hook/battle_packets.h) |
| 命名/同名不同契约 | HorseMemberInfo 使用 camelCase，线上 JSON 不变；封包下标与灵玉分解串分别命名；空白裁剪复用一个工具 | [赛马状态](../include/internal/activity_states_internal.h)、[背包](../src/hook/bag_items.cpp)、[工具](../src/core/utils.cpp) |
| 版本“集中但仍重复” | 单个版本字面量派生显示、数值与窗口标题；UI 在导航后接收 metadata | [版本](../include/hook/hook_lifecycle.h)、[界面桥接](../resources/ui/js/base-bridge.js) |
| 近千行战斗函数混合解码/状态/展示 | 按 opcode/round command 拆短处理函数，保留整包锁与事件顺序，展示独立 | [战斗解析](../src/protocol/battle_packet_parser.cpp)、[展示](../src/protocol/battle_packet_presentation.cpp) |
| 最新活动单文件职责过宽 | 不可变目录、纯 DTO 解码、请求构造与运行控制分开；活动清单、协议字段、时序不重写 | [目录](../src/hook/latest_activity_catalog.cpp)、[DTO](../src/hook/latest_activity_response.cpp)、[请求](../src/hook/latest_activity_requests.cpp)、[运行](../src/hook/latest_activities.cpp) |
| UI 七千多行集中维护 | 拆为页面壳、CSS 和职责 JS；构建期重新嵌入为自包含资源，不改变运行部署 | [页面](../resources/ui.html)、[生成器](../scripts/embed_html.py) |
| 生成链路与文档过期 | CMake 显式登记新源码/UI 依赖及配方再生成目标；旧活动分析合并为历史索引，保留有用协议证据 | [构建](../CMakeLists.txt)、[文档索引](README.md) |

## 协议依据

- 深挖字段顺序与活动族请求/响应配对，依据本机 MainGame 与 MainGame_remote 的反编译证据核验；缓存位于仓库忽略的 `swf_cache/`，不随源码提交。请求与回包数值不同是正常设计，必须按控制器发送与模型接收路径配对。
- 登录解析只提交 AS3 已确认的身份前缀，不推测依赖客户端上下文的条件尾部。

## 不再复述为当前缺陷的历史条目

TLS 校验关闭、退出顺序写反、旧自由函数无界读取、命令全文子串匹配、_wtol 截断等历史问题已有相应修复。旧报告还包含妖怪背包请求/响应族误报，本版删除其结论。没有新证据不得重新列为现存缺陷。

显式 join 的基础设施线程不能仅因出现 std::thread 就被判为裸 detach；受管业务线程和有明确收尾的收包/赛马基础设施各有生命周期。保持现有 RequestStopAll → JoinAll → 业务清理 → Hook 卸载安全顺序。

## 构建与验证状态

- 本轮不新增回归测试文件，不改变用户已有协议功能范围。
- 独立静态交叉 review 已完成：战斗拆分、活动拆分、协议/初始化与日常会话清理，未发现本轮新增的阻断问题。
- 2026-12-03 使用现有 build_new 配置显式重新生成工程并执行 clean-first Release 全量编译/链接：**退出码 0，0 编译告警，0 编译错误**。新拆分模块均已参与编译，UI 生成头由构建脚本生成。
- 产物为 [WebView2Demo.exe](../build_new/bin/Release/WebView2Demo.exe)；源文件格式检查通过，生产源码与内部头对兼容聚合头的引用已归零。
- Python：7 个正式脚本 AST 语法检查通过；JS：15 个职责资源及展开后的 2 个 classic 脚本语法通过。展开 UI 不残留运行时外链 CSS/JS，现有单文件部署方式不变。
- 临时构建/静态检查脚本在验证结束后删除，未新增回归测试或保留检查产物。保留正式构建产物与既有协议证据。
- 未登录游戏做真实对局、扫荡或奖励验证。编译/静态检查不替代运行验收，不能称为“所有活动联机通过”。

## 维护边界

不靠一轮拆分承诺未来不再积累技术债；新增流程继续遵守 [AGENTS](../AGENTS.md)，将协议解析、状态 owner、展示与发包拆开。大文件是否需要继续拆分应由职责和修改冲突决定，不按行数机械切块。业务行为验证按 [项目说明](../README.md) 的检查点执行。
