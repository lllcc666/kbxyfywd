# 卡布西游浮影微端

Windows x64 游戏辅助桌面程序：Win32 C++17 外壳、WebView2 界面、ATL WebBrowser 游戏承载与 MinHook 封包拦截。UI、WebView2Loader 及 zlib 实现均随 exe 嵌入；运行需要系统 WebView2 和 VC++ 运行库。

## 构建

环境：Visual Studio 2022（MSVC v143、Windows SDK、ATL）、CMake 3.16+、Python 3、vcpkg x64 的 MemoryModule 与 WebView2 SDK。

```powershell
$env:VCPKG_ROOT = 'C:\tools\vcpkg' # 替换为本机路径
& "$env:VCPKG_ROOT/vcpkg.exe" install memorymodule:x64-windows webview2:x64-windows
# MSBuild 无法处理大小写重复的代理环境变量，配置/构建前清除。
Get-ChildItem Env: | Where-Object { $_.Name -match '^(?i)(no|http|https)_proxy$' } |
  ForEach-Object { Remove-Item -Path ('Env:' + $_.Name) -ErrorAction SilentlyContinue }
cmake -S . -B build_new -G "Visual Studio 17 2022" -A x64
cmake --build build_new --config Release --target WebView2Demo
```

`VCPKG_ROOT` 可用同名环境变量初始化，也可用 `-DVCPKG_ROOT=...` 显式指定；[构建配置](CMakeLists.txt)验证依赖存在后才配置。产物：[WebView2Demo.exe](build_new/bin/Release/WebView2Demo.exe)。MSVC 使用 UTF-8、`/W4`，未开启 `/WX`；Release 使用 `/O1 /GL /LTCG`。

## 代码职责

| 模块 | 入口与边界 |
|---|---|
| 窗口/宿主 | [demo](src/app/demo.cpp)、[AppHost](include/core/app_host.h)：窗口、WebView2 启动、退出及宿主操作 |
| 前端消息 | [命令分派](src/core/web_message_handler.cpp)：提取顶层 type 后精确匹配；不使用全文子串猜动作 |
| UI 桥接 | [UIBridge](include/core/ui_bridge.h)：异步 JS、字符串转义、封包列表批量投递 |
| 线程/等待 | [ManagedThread](include/core/managed_thread.h)、[共享等待原语](include/internal/hook_shared.h)：停止、超时与退出回收 |
| Hook | [收发与分发](src/hook/wpe_hook.cpp)、[回包等待器](src/hook/response_waiter.cpp)：不在 recv 中同步执行可能等待网络的业务 |
| 通用协议 | [ByteReader](include/protocol/byte_reader.h)、[PacketBuilder](src/protocol/packet_builder.cpp)、[通用解析](src/protocol/packet_parser.cpp) |
| 场景协议 | [scene_protocol](include/protocol/scene_protocol.h)：通用进/退出场景，不再附属于跳舞或玄塔 |
| 战斗 | [解码与状态](src/protocol/battle_packet_parser.cpp)、[展示序列化](src/protocol/battle_packet_presentation.cpp)、[BattleSession](include/protocol/battle_session.h) |
| 最新活动 | [运行控制](src/hook/latest_activities.cpp)、[不可变目录](src/hook/latest_activity_catalog.cpp)、[DTO 解析](src/hook/latest_activity_response.cpp)、[请求编码](src/hook/latest_activity_requests.cpp) |
| 其他活动 | [活动接口目录](include/activities/)、[实现目录](src/hook/)；状态归 owner，Hook 通过事件接口通知 |

头文件按职责直接包含。历史兼容入口 [wpe_hook](include/hook/wpe_hook.h) 保留，但生产源码及内部头不再依赖其聚合导入。网络接口不导出窗口、战斗策略和采集私有状态；协议 JSON 字段保持线上拼写，不随本地字段改名。

## 前端与资源生成

- [UI 页面壳](resources/ui.html) 维护 DOM；[样式](resources/ui/styles/main.css) 与 [JS 职责资源](resources/ui/js/) 分开维护。classic 脚本的先后顺序及全局处理函数保持兼容。
- [嵌入脚本](scripts/embed_html.py) 在构建期展开本地 CSS/JS 并合并相邻普通脚本，产出自包含 [UI 生成头](embedded/ui_html.h)。exe 运行不读取这些外部源码资源。生成器拒绝远端 URL、绝对路径及越出资源根的路径。
- 新增资源必须加入 [CMake UI_ASSETS](CMakeLists.txt)；修改任一资产都会触发重新嵌入。不要手改生成头。
- 窗口/UI 版本均由 [版本常量](include/hook/hook_lifecycle.h) 的单个字面量派生，导航成功后通过 metadata 回调同步到界面。
- 活动进度传递显式 phase，不根据中文文案推导运行状态；动态字符串统一用 `UIBridge::EscapeJsonString`。

## 主线配方生成

[生成器](scripts/gen_story_recipe.py) 从本地任务/NPC XML 和 taskprop 缓存生成 [配方头](include/activities/story_task_recipe.h)，校验缺失记录，拒绝无意删除已有节点。缓存不是普通源码依赖，也未完整分发，因此**普通构建不会自动改写配方**。需要更新时显式执行：

```powershell
cmake --build build_new --config Release --target regenerate_story_recipe
```

更新后复核生成差异并重建程序；不要以缺失缓存生成缩水表，不得手改生成头。

## 开发约束与验证

硬约束见 [AGENTS](AGENTS.md)，当前修复范围与验证状态见 [维护记录](docs/code-audit-report.md)。本轮按要求不新增回归测试。现有 [CI](.github/workflows/ci.yml) 检查 Python/JS 语法、资源生成、Release 编译链接，并在 finally 中清理临时生成物。

编译通过不等于游戏流程验证通过。实际交付还应检查：

1. UI 加载、版本、封包列表与状态颜色正确。
2. Hook 生效；失败提示明确且辅助发包不会继续。
3. 深挖查询成功、零次数与失败路径；赛马运行/等待/停止/失败状态。
4. 战斗开场、回合、结束及活动暂停/恢复。
5. 退出时先停线程，再清业务与 Hook；未退出线程不得触发卸载。

## 文档

[文档索引](docs/README.md) 区分维护规则、当前实现索引、有日期的协议证据与历史考古。在线活动以当期入口和源码目录为准，不能用旧分析里的“已接入/最新”描述代替验证。按 [忽略规则](.gitignore)，仅文档索引、当前整改记录和压缩后的历史协议索引入库，其余研究资料仍留在本机。

## 项目与许可证

[GitHub 仓库](https://github.com/lllcc666/kbxyfywd) · [问题反馈](https://github.com/lllcc666/kbxyfywd/issues) · MIT License
