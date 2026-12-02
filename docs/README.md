# 文档索引

## 当前维护入口

- [项目说明](../README.md)：环境、构建、模块职责、UI/配方生成与人工验收。
- [协作硬约束](../AGENTS.md)：线程退出、协议读取、状态、注入和命名约束。
- [当前整改记录](code-audit-report.md)：本轮已处理范围、依据及验证边界，替代旧长篇审计。

## 当前实现索引

活动实现以源码和当期服务端响应为准：[目录](../src/hook/latest_activity_catalog.cpp)、[DTO](../src/hook/latest_activity_response.cpp)、[请求](../src/hook/latest_activity_requests.cpp) 与 [运行控制](../src/hook/latest_activities.cpp)。历史协议线索单独收录于下方索引，不代表当前活动开放状态。

## 历史考古

- [历史活动协议索引](legacy-activity-protocols.md)：合并原 641/666/684/717/805 五篇零散旧分析，移除失效的接入步骤、旧代码落点和“最新”断言。不要用它替代 AS3/运行回包核验。

只提交当前整改记录与压缩后的历史协议索引。其余任务/周活动研究资料按仓库原有 `.gitignore` 规则保留在本机，不在本次提交中公开。
