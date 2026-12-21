# 构建与性能排障记录

## Linux 链接 ORM 使用方时找不到 libdata_bind.so

若 `libturbo_orm.so` 已构建，但 GNU ld 在链接
`orm_sql_plugin_matrix_test` 时报告 `libdata_bind.so ... not found`，
随后出现 `data_bind_message_plan_*` 未定义，先检查最终程序的链接输入。
Slate 到达共享库边界后不会继续遍历其内部链接依赖。
仅把 `data_bind` 放入 `turbo_orm.public.deps` 能导出 SDK 依赖和版本，
但在 [CI 50694383341](https://github.com/qigao/turbodb/actions/runs/50694383341)
的 Linux GCC、Clang 两种架构上仍然链接失败。

Linux 变体通过 `turbo_orm.public.libs` 显式传递同一 SaltsUtils SDK 的
`lib/libdata_bind.so`。验证时对 Linux x64 和 arm64 的 GCC、Clang
preset 执行完整构建、local 测试和安装，检查安装后的包只引用可迁移路径。
不要放宽未定义符号检查或在运行时路径中写入构建机的 SDK 目录。

## 首个过滤条件失败后误执行整表 UPDATE 或 DELETE

若按表名创建的写命令在升级核心后返回 `ORM_STATUS_INVALID_STATE`，
且错误信息包含 `all_rows`，先检查是否遗漏 `where` 或 `where_key`，
以及调用方是否忽略了过滤条件的错误。失败的条件会撤回自身的修改。
以前在 SQLite 内存表上，首个 `where` 收到空字符串指针后捕获异常
再执行 `affected()`，两行都被修改。事务内无条件 `remove` 也删除了
两行。两例在修复前均记录了 `expected 0 but got 2`。

现在核心在命令 Publisher 打开和直接执行前检查同一个查询的条件列表。
应修正过滤条件或停止执行。只有确认需要整表操作时才调用 C++ 的
`all_rows()` 或 C 的 `orm_query_all_rows`。两者与过滤条件互斥，
失败后先前的范围仍有效。原始 SQL 不受这个检查约束。旧程序升级
核心也会遇到新检查，使用新符号的程序需要配套核心。

Windows x64 `tests-mingw` 下，`orm_public_ownership_cpp` 验证误写被拒、
复合键中途失败不残留条件、补充范围后可执行及事务回滚。
`orm_public_ownership` 验证 C 直接执行和 Publisher、占用与关闭。
`orm_owner_checked` 覆盖已被借用的查询拒绝修改。ORM 本地 59 项通过。

## PostgreSQL 浮点参数跟随程序的小数点设置

若同一条带浮点参数的查询只在使用逗号小数点的环境里失败，先检查
`orm_postgres_encode_value` 的输出。修复前 `orm_postgres_async` 在
Windows x64 `tests-mingw` 下复现了 `1.25` 变成 `1,25`。原先读取令牌
指定 C 数值区域设置，写入时直接用 `snprintf`，依赖调用方的设置。

`orm_text_format_double` 现在复用读取端的数值区域设置。Windows
显式传入区域对象，POSIX 只在当前线程格式化期间切换并恢复。更新
PostgreSQL 驱动即可，应用无需修改全局 `LC_NUMERIC`。本地
`orm_postgres_async` 验证了小数点、调用方设置、负零、有限值边界
和非有限数拒绝，`orm_postgres_flow` 验证了游标读取。两套使用本地
编解码和模拟输入，未连接 PostgreSQL 服务器。

## C++ 空字符串指针与 SQL NULL

`const char *p = nullptr` 传入字符串列名的 `where` 时，旧的
`detail::value(const char *)` 直接构造了零长度 TEXT。在 SQLite
诊断用例中，`where("label", ORM_COMPARE_EQUAL, p)` 把空字符串行
的分数从 1 改成了 9。`bind` 和 `set` 也曾接受空指针。现在三个入口、
模型键和类型化谓词共用 `orm_model.hpp` 的 C 字符串转换，在形成视图
前抛出 `ORM_STATUS_NULL_VALUE`。使用 `nullptr` 或 `orm_null()` 表示
SQL NULL，用 `""` 或 `std::string_view{}` 表示空文本。旧调用方需
重新编译。C 层已编码的零长度 TEXT 保持原语义。

Windows x64 `tests-mingw` 下，`orm_public_ownership_cpp` 验证原值仍为
1、拒绝空指针不消耗绑定位置或修改已有查询，以及显式 SQL NULL 和
空文本各自只更新一行。

Salts 的 `tstr` 是 `char *` 的别名，直接作为参数传入会按 C 字符串
取长度。C++ 调用使用 `bind(tstr_to_v(s))` 或直接传入 `vstr`，C 调用
使用 `orm_text_v(view)` 或 `turbodb_text_v(view)`。只对真实的 `tstr`
调用 `tstr_to_v`。`orm_cpp_flow` 验证绑定后修改或释放原缓冲区，
SQLite 仍收到含零字节的三字节文本。

## 映射名切片与 CMeta 字段名

若字段名来自较长缓冲区，直接把 `std::string_view::data()` 或 `vstr.data`
交给 CMeta 会读到切片末尾之后。`orm::model` 借用静态视图。`model_plan` 按长度
验证字段名，在首次遇到别名时为别名容器预留空间，持有以零结尾的
副本，避免后续插入让 CMeta 保存的短字符串指针失效。C++ 常量映射
直接写 `"name"` 或使用 `constexpr std::string_view`。已有 `vstr` 也能
直接传入，C 运行时始终接收 `vstr`。`orm_public_ownership_cpp` 用带多余
后缀的表名、成员名及两个列别名验证了查询与写入，并验证无效视图和
超出字节预算的文本不会占用绑定位置。

## 空范围或全 NULL 外键在连接关闭或事务结束后仍能加载

`has_many` 和 `belongs_to` 在没有待查询的键时不会打开游标。C 或
C++ 关闭连接或结束事务后，句柄仍可非空。仅检查连接时，空范围能
接受其他连接的事务或已回滚事务，全 NULL 外键能接受经 C 接口提交
的事务。修复前两个正式用例均复现了预期 `INVALID_STATE` 却返回成功。

`orm_association.hpp` 在读取输入前按是否传入事务调用
`orm_transaction_check` 或 `orm_connection_check`。事务检查先锁连接
再锁事务，与关闭路径一致。核心对跨连接、终止性错误或已结束事务
返回 `ORM_STATUS_INVALID_STATE`，对控制操作中的事务返回
`ORM_STATUS_BUSY`。检查不调用驱动、不占执行名额。若 SQLite 已隐式
回滚而核心尚未获知，仍须按原有契约确认回滚或释放事务。升级关联
加载头文件时一起部署导出这两个符号的核心。

Windows x64 `tests-mingw` 下，`orm_cpp_schema` 和 `orm_cpp_message`
分别通过 35 和 26 个用例，含有效事务零查询和错误事务不消耗源查询。
`orm_owner_race` 验证提交、回滚、保存点的回调窗口，`orm_owner_checked`
与 `orm_owner_failure` 验证名额已满、提交结果未知和连接丢失的诊断。

## Session 在连接关闭后仍能读取缓存，或提交失败后再次写入

若 `db.close()` 成功后 `session.find` 还能命中缓存，检查核心与
`orm_unit_of_work.hpp` 是否配套。关闭连接后，调用方持有的句柄仍可
非空。`orm_connection_check` 在所有者锁内检查连接状态和终止性错误，
不占用驱动，不检测尚未报告的断连。`close` 因待执行命令返回
`ORM_STATUS_BUSY` 时，连接仍可用。连接丢失、提交结果未知或清理失败
则会拒绝新的编辑操作。

另一个触发条件是借用连接被移走，`commit()` 返回
`ORM_STATUS_INVALID_STATE` 后又把连接移回。旧代码先检查连接再结束
工作单元，第二次提交能写入旧队列。现在先结束编辑、清空索引并接管
队列，再检查连接，异常路径也会释放命令。旧版调用方应在提交失败后
立即丢弃该工作单元。提交结果未知时先核对数据库。

Windows x64 `tests-mingw` 下，`orm_public_ownership_cpp` 修复前复现
原值 10 被二次提交写为 11，以及关闭后空提交返回成功。修复后 49 个
用例全部通过，覆盖 C 和 C++ 关闭、BUSY、失败后释放命令和对象寿命。
`orm_owner_checked`、`orm_owner_failure` 与 `orm_owner_cleanup` 验证
终止性错误的状态与诊断。

## 布尔字段的集合条件无法接收 std::vector<bool>

若 `field.not_in(std::vector<bool>{false})` 在模板匹配时报错，检查
集合元素的判定方式。本地 LLVM MinGW 的 libc++ 解引用布尔向量的
const 迭代器可能返回代理对象。直接用解引用结果推导类型时，
`orm_public_ownership_cpp` 的合法布尔集合编译期断言失败。现在
`orm_predicate.hpp` 以迭代器的 `value_type` 校验并读取元素，保留
原生布尔和整数的类型边界。Windows x64 `tests-mingw` 的该套件
通过 70 个用例，覆盖布尔向量查询及布尔与整数集合互传时的编译期拒绝。

## ORM 布尔字段写入后读回失败

先区分失败发生在模型映射还是游标取行。生成模型在查询前报
`unsupported mapped field representation` 时，检查 IDL `bool` 的 CMeta
描述符。SaltsUtils 生成的成员是 `uint8_t`，语义是 `salts.bool8.data`。
使用更新后的 `orm_model.hpp` 重编译调用方，按描述符区分普通字节和
布尔值。对可选字段写入零时仍要将 `field_state` 设为 `value`。

SQLite 插入成功后，若 `rows.next` 报 `databind=6` 且路径指向布尔列，
检查返回令牌。SQLite 和 MySQL 整数列返回整数，DataBind 要求布尔令牌。
更新 ORM 核心后，类型化行按列名匹配目标，仅对 `CMETA_DATA_BOOL`
转换整数 0 和 1。遇到其他值应核查实际存储类型和内容。动态查询仍可
用 `orm_result_value_kind` 查看原始类型。

Windows x64 `tests-mingw` 下，`orm_public_ownership_cpp` 和
`orm_cpp_message` 分别复现过取行和建模失败。修复后两套测试分别通过
45 和 24 个用例。`orm_mysql_cursor` 和 `orm_postgres_flow` 使用模拟
数据源验证实际游标到类型化行的转换，未连接外部数据库。

## 保存 C++ 查询管道时触发已删除的复制构造

若 `auto pipeline = std::move(rows).pipe().take(n)` 报
`call to deleted constructor of 'flow'`，检查编译时使用的 `orm_flow.hpp`。
原来的 `take`、`filter` 和 `map` 对临时管道也返回左值引用，按值保存时
会尝试复制，改用引用保存则会悬空。`orm::config` 的临时链也有同样的
引用失效问题。更新头文件并一起重编译调用方，临时链按值保存，具名
对象继续原地修改。旧头文件可先保存 `pipe()` 的返回值，再单独调用操作符。

Windows x64 的 `tests-mingw` 下，修复前 `orm_cpp_flow` 的类型断言及
保存管道编译失败。修复后 `orm_cpp_flow` 和 `orm_owner_cpp_flow` 各
16 个用例通过，包含保存配置、移动带筛选和映射的管道及订阅后按需取行。

## SQLite 原始 SQL 和结构化更新的影响行数

若同一条业务更新使用 `db.raw(...).affected()` 返回 2，使用
`db.update("events")...affected()` 返回 1，先检查触发器。
`orm/backends/sqlite/backend.c` 的 `orm_sqlite_execute_impl` 对原始
SQL 计算 `sqlite3_total_changes64` 的前后差值，结构化写入则取
`sqlite3_changes64`。C++ 直接返回驱动计数。按更新目标行数做并发
检查时使用结构化写入，并在同一事务内检查结果。

Windows x64 的 `tests-mingw` 下，`orm_public_ownership_cpp` 验证了
两种写法都只更新一行、各自触发一次审计写入，返回值依次为 2 和 1。

## SQLite upsert 返回主键或空结果

`affected()` 返回驱动报告的影响行数。需要生成的主键时，在同一条
参数化写入中使用 `RETURNING`，按 CMeta 的成员名称给物理列起别名。
确定返回一行时使用 `one<Account>(tx)`。若冲突分支的 `WHERE` 不满足，
`first<Account>(tx)` 返回空句柄。`first` 在收到一行后可以提前结束。
需要检查后续执行错误且允许零行时，通过 `open<Account>(tx)` 读取至
结束并释放游标，再提交或回滚事务。收到主键时，调用方仍需确认提交结果。

Windows x64 的 `tests-mingw` 下，`orm_cpp_schema` 用生成的唯一索引
验证了插入和更新返回同一个主键、原值未变时没有返回行、回滚后记录消失。

## ORM 单行读取的重复行与预算错误

若 `one()` 在第二次读取时抛出 `orm::flow_error`，先检查驱动返回的错误、
解码目标和 `max_result_rows`。例如 SQLite 在行数上限为 1 时读到第二行，
会先报告预算超限。只有第二行也成功解码，才能以 `ORM_STATUS_CONSTRAINT`
报告多行。`limit(1)` 会截断查询，无法验证原结果是否唯一。

Windows x64 的 `tests-mingw` 下，`orm_cpp_schema` 验证了同一 JOIN 在该
预算下用 `count()` 返回 4，改用投影的 `one()` 则报告读取失败。
`orm_public_ownership_cpp` 另覆盖了第二行解码失败及正常的重复行。

## ORM 翻页时重复读到上一页末行

若已按唯一键排序，仍在下一页读到上一页末行，检查两次读取之间是否有
新行排在已读行之前。`offset(n)` 在当前结果中跳过前 n 行。固定父键
`account` 后，按 `sequence` 升序读取 10、20，再插入 5，`offset(2)`
会读到 20、30。改用 `sequence > 20` 只读到 30。需要一致快照时仍须选择
合适的事务隔离级别。JOIN 可能重复根表的键，应按最终结果判断唯一性。

Windows x64 下运行 `slate test --preset tests-mingw --label local --filter orm_cpp_schema`
验证了上述两种读取结果和 `limit(0)` 的空结果。

## SQLite 事务已回滚但最终释放触发清理失败

若触发器执行 `RAISE(ROLLBACK, ...)` 后进程报
`ORM cleanup failed (9): SQLite transaction is no longer active`，检查驱动与
ORM 对回滚归属的判断。此前命令失败时驱动清除了活动标志，最终释放时
ORM 仍要求回滚，驱动把第二次请求当成清理失败。带 `RETURNING` 的语句还
可能在游标取行时回滚，命令返回点无法覆盖这条路径。

SQLite 驱动通过[回滚通知](https://www.sqlite.org/c3ref/commit_hook.html)
解除当前事务与连接的关联，并在原句柄保留一次回滚确认。回调只改本地
状态。显式回滚或最终释放消费确认，不向后续事务发送 SQL。普通 `ABORT`
只撤销当前语句，实际清理失败仍按原有隔离策略上报。

Windows x64 使用 `slate test --preset tests-mingw --label local --filter orm_public_ownership_cpp`
在修复前复现了进程退出。修复后 32 个用例通过，覆盖原错误传播、游标回滚、
过期句柄和语句级失败。另用 `orm_cpp_schema` 与 `orm_cpp_message` 在两个
连接之间验证同列冲突、独立列合并、缓存和 SQL NULL 的原值条件。

## ORM 生成表绑定的编译和链接诊断

若 `select<Row>()` 报 `Missing ORM table mapping`，先检查调用点是否能看到
`.orm.hpp` 或 `orm::model<Row>` 特化。单独声明行绑定只能让投影和显式查询
识别结果类型。若表映射可见但编译报 `Missing ORM row binding`，检查共享头
是否在包含映射前定义 `ORM_SQLITE_DECLARE_TABLE`。若缺失的是链接符号
`row_data`，检查是否恰有一个源文件在首次包含共享头之前定义
`ORM_SQLITE_BIND_TABLE`。生成头使用 `#pragma once`，再次包含不会补生成定义。
旧模板需要重新生成映射，逐表声明和绑定仍可保留。

在 Windows x64 的临时分支中，用 `slate test --preset tests-mingw --label local --filter orm_public_ownership_cpp`
编译缺表、缺行绑定、缺表结构、缺子表外键元数据和给会话传入行值这五个
错误调用，LLVM MinGW 分别输出预期的五条静态断言。`orm_checkout` 用逐表
绑定和按表自动展开两种写法均通过。已移除临时用例和分支，`orm_cpp_schema`
长期覆盖跨编译单元的声明与定义。其他编译器的报错格式未验证。

## ORM 空指针主键和 SQLite 浮点参数

若文本主键查找或删除误命中空字符串，检查实参在转换为 `vstr` 之前
是否已经是空的 C 字符串指针。转换后长度为零，无法再区分空指针和
显式的空文本视图。`checked_key_parts` 现在通过共用的 `detail::value`
拒绝空字符串指针。用 `orm_cpp_message` 的复合键用例验证删除后空文本行
仍存在，同时覆盖会话缓存命中与延迟删除。

若 SQLite 的 REAL 列更新后意外变成 NULL，检查传入的 double 是否为
NaN。SQLite 绑定 NaN 时可能成功返回并写入 NULL。驱动在
`sqlite3_bind_double` 前拒绝该值。Windows x64 的 `tests-mingw` 下，
`orm_public_ownership_cpp` 验证原值 3.5 保留，`orm_sqlite_plugin`
验证返回 `ORM_STATUS_OUT_OF_RANGE`，同一连接仍能绑定显式 NULL。

## Slate 在并行编译期间探测 LLVM MinGW 超时

若 `tests-mingw` 报 `no usable toolchain`，且具体错误是固定路径的
`clang.exe exited with state timed_out and status -1`，保留失败日志，
用同一路径执行 `--version` 并计时。一次 Windows x64 安装验证中，
有其他编译进程运行时该命令耗时 4624 ms，编译结束后降到 65 ms，
两次都返回 Clang 23.1.4。耗时变化提示可能有负载竞争，不能据此
断定所有工具链错误都是超时。

确认同一编译器恢复正常后，用原 preset 和参数重新执行安装。本次
`slate install --preset tests-mingw --target orm_cpp --prefix out/tests-mingw/orm-unit-of-work-stage`
安装 39 个文件，抽查的 10 个头文件及生成模板与源码哈希一致。
若版本探测本身失败或超时持续，保留失败状态并排查该工具链。

## SQLite 外键结构一致但按名称加载关联失败

若 `sqlite_schema_diff` 返回空，而 `belongs_to` 或 `has_many` 指定
外键名后返回 `ORM_STATUS_INVALID_ARGUMENT`，检查生成的 `*.orm.hpp`
是否保留了 `db_foreign_key` 的第一个参数。SQLite 的
`pragma_foreign_key_list` 只提供列对、目标表和动作等信息，无法还原
约束名。用匹配的 `orm/schema/sqlite_model.mustache` 和 SaltsUtils
`salts-idlc` 重新生成映射，确认 `sql_constraint_name` 已写入
`foreign_keys()`。Windows x64 的 `tests-mingw` 下，`orm_cpp_schema`
验证了同表双外键 `payer` 和 `payee` 可分别匹配，省略名称时拒绝歧义。

## 远程 MySQL 用例报告未观察到慢查询

`orm_mysql_driver_live` 报 `MySQL server did not observe the dispatched delayed SELECT`
时，先区分客户端等待 TLS 握手和服务端执行 `SLEEP`。旧用例在唯一的调度线程上
同步查询 PROCESSLIST，查询返回前无法推进被观察的连接。通过 SSH 隧道访问
MySQL 8.4.13 时，改为异步后的首次确认耗时 2150 毫秒，已超过原先的 1 秒窗口。
若前序步骤已经失败，后续 B 库的 100 仍是初始值，尚未执行加 10 的写命令。

现在慢查询和观察查询由同一个调度器推进，最多同时占用两个操作。
测试的 ORM 超时为 5 秒，慢查询为 10 秒，连接读超时为 15 秒。
这能区分 ORM 主动隔离连接和传输层先报 `CNet connection failed`。
生产超时设置不变。Windows x64 `tests-mingw` 通过
`slate test --preset tests-mingw --label e2e --filter orm_mysql_driver_live`
验证服务端实际等待、取消复用、超时隔离及带条件的算术更新和回滚。
重跑前要恢复两个测试库的初始数据，完整原生测试另需
[MySQL 测试表](orm/readme.md#build-and-test)。

## MySQL 整数聚合与插件链接

MySQL 整数 SUM 在二进制行中可以是 NEWDECIMAL 字节。普通 DECIMAL
按文本传递，只有计划声明为 `ORM_AGG_SUM_INT64` 的列才交给
`orm_text_token_sint` 做有符号范围校验。游标创建时复制列标记，避免异步
取行时引用已释放的驱动计划。

若静态游标测试通过而插件链接报 `undefined symbol: orm_text_token_sint`，
检查插件自身的源文件清单。该内部符号不在核心公开导出中。与 PostgreSQL
插件一样编入 `orm/src/flow/orm_text_token.c`，独立编译游标的正式 e2e
目标同样声明该源码。Windows x64 的 `tests-mingw` 下，`orm_mysql_cursor`
验证计划销毁后读取负数和拒绝越界值，重新链接插件后 `orm_cpp_message`
通过 9 个用例、79 条断言。

## 普通 UPDATE 正常，加减操作报 ABI 不匹配

若驱动可加载，普通 `set` 成功，只有 `increment` 或 `decrement`
在读取计划时报 `ORM_STATUS_ABI_MISMATCH`，核对插件是否支持
`ORM_DRIVER_PLAN_ARITHMETIC`。旧驱动桥不识别该标志。带此标志时，
每个 `assignment_at` 都要传入 `orm_driver_adjustment` 的首成员地址，
并将头部大小设为完整结构体大小。混合命令中的普通赋值也需要完整大小。
只传前缀会丢失加减方向，宿主会拒绝该请求。

使用同一轮头文件构建并部署核心和驱动，统一使用 `TURBODB_ABI_VERSION`。
Windows x64 `tests-mingw` 的
`orm_driver_plan_view` 验证短输出被拒绝，`orm_driver_backend_bridge`
验证缺失或错误的操作、重复列和无效数值均不会生成可执行计划。

## 多列排序升级后，驱动在加载阶段报契约版本不匹配

若 `orm_runtime_load_driver` 返回 `ORM_STATUS_ABI_MISMATCH`，错误包含
`TurboDb.Driver contract version mismatch`，先核对实际加载的插件路径。
多列排序用 `order_count` 和 `order_at` 取代单个 `ordering` 回调，
查询计划布局已变。即使应用只做单列查询，也要用同一批头文件重新构建、
部署核心和所有驱动。首次发布的 0.1.18 使用应用 ABI 4、驱动 ABI 3 和
契约 5。重发后统一使用 `TURBODB_ABI_VERSION`，同名旧包必须按新清单
重新校验。仅修改插件声明的版本会让宿主按错误布局读取计划。
`tests-mingw` 下的 `orm_runtime_registry` 已验证旧契约被拒绝且驱动未注册，
`orm_driver_backend_adapter` 已验证旧连接和操作表 ABI 被拒绝。

## 投影到没有表映射的 DataBind 消息

若普通查询成功，投影或 JOIN 在驱动的 `describe` 返回
`ORM_STATUS_ABI_MISMATCH`，检查驱动是否为 `orm_driver_select_meta`
提供了完整输出空间。只读旧前缀会丢失 JOIN 数量，宿主会拒绝该请求。
按同一批头文件构建驱动和宿主。旧前缀拒绝及连接顺序已通过
`orm_driver_plan_view` 和 `orm_driver_backend_bridge` 验证。

生成的结果消息可以没有 `db_table`。读取 presence 和 null 位时使用
MessagePlan 的原始 CMeta 字段顺序，避免实例化要求表映射的
`mapping_for<Row>()`。Windows x64 上运行
`slate test --preset tests-mingw --label local --filter orm_cpp_message`
通过 8 个用例、70 条断言，含左连接未匹配、约束失败和异步复制。

## DataBind 默认值和可空字段的生成模式

SaltsUtils 0.1.18 在仅指定 `--lang c --output` 时会拒绝带默认值的
Contract-only NativeSourceIR。需要 MessagePlan 的模型使用同一份 schema
和 `--source-output` 生成拥有资源的 C 记录与 codec，在所属目标中编译
生成的 C 源。该源直接调用 `cserde_writer_finish`，需要在目标中显式声明
`cserde`。只依赖 `orm_cpp` 和 `data_bind` 会在链接时丢失该符号。

普通 CMeta 字段的生命周期不涵盖 DataBind 的 presence 和 null 位图。
用 `ORM_DECLARE_MESSAGE` 和 `ORM_BIND_MESSAGE` 绑定生成类型，避免复制或
移动后丢失显式 NULL。Windows x64 的
`slate test --preset tests-mingw --label local --filter orm_cpp_message`
已通过 6 个用例、51 条断言，覆盖真实 SQLite 插件、默认值、事务与异步订阅。

## SaltsUtils 生成行的 CMeta 绑定和复合主键

使用 SaltsUtils 0.1.18 的 `salts-idlc --lang c` 时，生成的
`*_native_cmeta_bind` 提供 VIEW。ORM 行需要 `*_native_cmeta_value_bind`
提供的 VALUE 生命周期。生成的描述符指向绑定对象的内部字段，初始化后复制
绑定对象会使这些指针仍指向原对象。用 `ORM_DECLARE_DATABIND_ROW` 在共享头声明，
在一个源文件中用 `ORM_BIND_DATABIND_ROW` 完成原位绑定。

如果手写映射换成生成映射后按键查询返回空行，检查参数顺序。手写映射使用
CMeta 字段顺序，生成映射使用 `db_primary_key(order)`。运行
`slate test --preset tests-mingw --label local --filter orm_cpp_schema`
已验证顺序相反的两个键，以及游标释放后仍可读取和销毁的文本、字节字段。

## 带 OR 的查询在驱动读取条件时报 ABI 不匹配

如果普通查询成功，带 OR 的查询在 `predicate_at` 返回
`ORM_STATUS_ABI_MISMATCH`，先核对 `ORM_DRIVER_PLAN_GROUPED` 和输出结构大小。
分组查询需要 `orm_driver_grouped_predicate` 的完整大小，仅读取旧前缀会丢失
连接方式与括号。同步部署支持分组的核心和驱动，保留普通查询的原始布局。
`orm_driver_plan_view` 和 `orm_driver_backend_bridge` 已覆盖前缀过短和括号不平衡，
`orm_public_ownership_cpp` 已通过真实 SQLite 插件验证分组后追加主键的结果。

## ORM 反射行能直接读取，但 CFlow 订阅失败

在 CMeta 0.1.17 中，`cmeta_reflect_value` 为 DataDesc 提供字段级生命周期，
生成的存储 TypeDesc 却没有 traits。直接 `next` 可以解码，订阅时 CFlow
还需要复制、移动和销毁行。用 `ORM_BIND_ROW(Row)` 在一个源文件中定义绑定，
共享头只写 `ORM_DECLARE_ROW(Row)`。这让所有调用方使用同一份生命周期操作，
避免按字节复制 `tstr` 等拥有资源的字段。

静态测试中的 `connection(config)` 可使用测试工厂。验证共享库时，用
`orm::runtime` 显式加载 SQLite 插件并连接。通过
`slate test --preset tests-mingw --label local --filter orm_cpp_flow`
验证了异步交付和订阅关闭后保留的文本，改用过滤器 `orm_public_ownership_cpp`
验证了真实插件、跨文件行绑定和连接释放顺序。

## Linux GCC ARM64 与 Windows MSVC 编辑器构建

[首次扩展矩阵](https://github.com/qigao/turbodb/actions/runs/49044275124)中，
ARM64 GCC 拒绝 x64 的 `-fcf-protection=full`。两个 GCC 预设共享告警和栈保护，
分开选择 x64 的控制流保护与 ARM64 的 `-mbranch-protection=standard`。
Slate 0.1.26 将 `/DEF:$root/lexilla/src/Lexilla.def` 原样传给 MSVC，导致 LNK1104。
生成编辑器工程时从已解包的 Lexilla 源目录传入绝对路径后，本地 MSVC x64
已用 `app/build_editors.py` 成功生成 Lexilla 和 Scintilla 两个 DLL。

## TurboDB 0.1.10 的 Android SDK 验收

完整安装会包含上游的 DataBind 运行库。首次 Android x64 和 ARM64 验收
均发现 SaltsUtils 0.1.11 的 `libdata_bind.so` 只有 4 KiB 对齐。
SaltsUtils 0.1.12 修复了上游链接配置。已从该版本两份正式 CI 归档提取
DataBind 和 Jinja 共享库，用 `llvm-readelf -lW` 确认每个 LOAD 段对齐到
16 KiB。TurboDB 继续检查安装目录内的全部 Android 共享库。

## 2026-12-02 从 CMake 切换到 Slate 0.1.21

- SDK 导出要求每个公开 include 路径及预编译链接库都有对应的安装映射。
  仅在源码树中链接通过，仍可能在打包时失败。迁移后已将正式发布的 Slate
  生成的 SDK 打包、解包到新路径，并检查七个公开包的所有相对路径。
- Windows 上手工部署下游时，消费程序需要 SDK 的运行时 DLL。Flowie 原有清单
  只复制 ORM DLL，启动时缺少 `libdata_bind.dll`。单靠 PATH 也未能加载
  PostgreSQL 插件。把 SDK 的 `libdata_bind.dll` 与 `cnet.dll` 放到下游
  测试程序旁后，`test_flowie_orm_runtime` 通过 10 个用例、84 个断言。
- Windows 的 `tests-mingw` 和 `tests-msvc` 都注册了与旧 CTest 基线同名的
  104 项，`--label local` 各通过 92 项。Studio 菜单测试在本机单跑耗时
  65.98 秒，55 个用例全部通过，故只将该项限时从 60 秒调到 120 秒。
- SQLite 的 1,028 个语料文件按测试构建时的目录内容枚举。
  Ninja 每次核对列表，只有内容变动才改写头文件。已验证新增子目录中的用例、
  删除用例和列表不变时的输出时间戳。

## Slate 的 Windows PostgreSQL 依赖与 Studio 资源

- 只有链接成功不足以确认插件可以加载。Windows 的 Slate 配置显式指定同一
  triplet 的 libpq 导入库与 DLL。MSVC 缓存缺少 libpq 的 pkg-config
  条目，LLVM-MinGW 本地缓存的 pkg-config 可以链接，但未把 DLL 带入测试
  目录。显式运行时依赖使 libpq 与 PostgreSQL 插件一起部署。
- Studio 和菜单测试共用资源生成任务。资源摘要编入生成的翻译单元，
  使资源发生变化时 Ninja 重链两个消费者。OpenWTL 与 CMake 共用固定摘要。
- LLVM-MinGW 与 MSVC 的 Slate 列表均与 CTest 的 104 项一致，两边
  `--label local` 各通过 92 项，包含 Studio 和插件用例。

## 2026-11-15 正式依赖与目录迁移验收

- 已核实最新正式发布：vcpkg-cache 0.1.3、OpenWTL 0.1.2、SaltsBase 0.1.8、
  CMeta 0.1.7、SaltsUtils 0.1.4、SaltsCNet 0.1.12。发布链接见根 README。
- SaltsCNet 0.1.12 的包名为 `SaltsCNet`，不能继续查找 `SaltsCore`。
  环境事实源统一为 `SALTS_CNET_VERSION` / `SALTS_CNET_ROOT`；本地 `.env`
  的相关版本和 SDK 根已与本仓库恢复回执对齐，其他机器设置保留。
- vcpkg-cache 预安装包不含 Studio 的 Scintilla/Lexilla；GmSSL 是静态
  Crypto/MySQL 的显式依赖。所有平台的现有 SDK 恢复入口现在显式执行项目
  manifest install，先准备完整依赖，成功后才发布恢复环境。
  vcpkg 构建端口所需编译器文件由该步骤内部调用共享 helper 准备，不向产品
  configure 导出 toolchain 路径，不把它们持久化到 `.env`。
- 2026-11-16 对照 TurboScript 与 http-services 的实际入口：二者均不加载
  外层 vcpkg toolchain，而是在根 CMake 中将预安装 triplet 加入
  `CMAKE_PREFIX_PATH`。TurboDB 已采用相同方式，移除了额外的
  `ConfigureLlvmMinGW.cmake` / `configure-llvm-mingw.py` 引导层。
  本地只配置 `LLVM_MINGW_ROOT`，编译器/target 仍由 presets 选择。
  清空所有派生 toolchain 变量、仅加载 `.env` 后，用户原命令
  `cmake --preset llvm-mingw-x64-release-user --fresh` 及该 preset 的完整 build
  均通过；Ninja 正常找到。日志见 `build/llvm-mingw-preinstalled-{configure,build}.log`。
  初次验证发现的四项运行时迁移失败已在下述 0.1.1 发布验收中修复。
- Lemon 使用该发布的 `Qigao.Lemon.Binary.1.0.0`，同时验证宿主 executable
  和 `share/lemon/lempar.c`，不能只恢复 re2c 或复用不同来源模板。
- 按用户确认移除 OpenWTL 子模块，改由 `app/CMakeLists.txt` 的 FetchContent
  下载固定版本、固定 SHA-256 的源码 ZIP。共享 SDK 下载器不接受该源码归档的
  codeload 重定向；源码依赖使用 CMake 原生归档校验，不修改 SDK 下载器的信任边界。
- 目录迁移后，ORM backends 必须由 `orm/CMakeLists.txt` 接回；模块 tests 的
  相对目录与源文件必须指向真实路径。`orm/types.h` 是共享头文件唯一源码，
  configure 时复制到构建目录的 `include/turbodb/types.h`，保持公开包含路径。

已执行的正式入口（同一 PowerShell 会话加载 `.env` / 恢复环境）：

```powershell
./cmake/ci/restore-native-sdks.ps1 -Rid windows-x64 -Profile windows-llvm-mingw-x64 -Local
cmake --fresh --preset native-release-user
cmake --build --preset native-release-user
./cmake/WithVs.cmd ctest --preset native-release-user -LE e2e --output-junit ctest-upstream.xml
cmake --build --preset install-native-release-user
```

恢复、完整 configure/build、正式 install 均成功。初次 CTest 88/92 通过；
0.1.1 发布验收修复后，本地 llvm-mingw CTest 92/92 通过。
没有跳过所选本地测试；外部数据库 e2e、MSVC、Linux/macOS、Android 由后续
正式发布 CI 分别核验，不把本地结果扩大为其他平台验证。
日志为 `build/native-release-{configure,build,tests,install}.log`，JUnit 为
`build/native-release-user/ctest-upstream.xml`。

用户确认 `drivers/mysql` 是有意的新标识，并授权恢复官方语料原文。
为 0.1.1 发布完成以下修复，未回退该新标识：

- **HIGH（已修复）** ORM ID 准入接受有界的斜杠命名空间，每段以小写字母
  开头；仍拒绝空段、路径遍历、反斜杠、嵌入 NUL 和非法字符。正式 registry
  测试覆盖这些边界，MySQL Plugin/共存测试通过，canonical ID 按实际 13 字节校验。
- **MED（已修复）** 官方语料来源路径恢复为 `mysql-test/...`，被误改的上游
  SQL 字符串、邮箱和提取片段恢复原文。`rebuild_mysql_corpus.py` 验证全部来源
  SHA-256 与行范围后重建 385 条语料，正式 corpus CTest 通过。
- **MED（已修复）** Studio 路径断言使用 `GetFullPathNameW` 返回的 Windows
  规范化分隔符，配置测试通过。
- 发布包按库文件名 `mysql` 查找 MySQL DLL，manifest 中仍记录新驱动 ID。
  ELF 闭包检查同时接受实际 SDK 的无版本 `libsalts.so` SONAME，仍要求每个
  NEEDED 与生产者 manifest 完全匹配。

用户要求发布 0.1.1 并推送全部代码，在推送时同步 GitHub CI variables：
`SALTS_BASE_VERSION=0.1.8`、`CMETA_VERSION=0.1.7`、
`SALTS_UTILS_VERSION=0.1.4`、`SALTS_CNET_VERSION=0.1.12`；
`VCPKG_CACHE_VERSION=0.1.3`。发布使用现有 `native-nuget-release.yml`，
由多平台构建、正式 CTest、install、包内容测试全部成功后发布 NuGet 和 GitHub Release。
本地发布验证日志为 `build/release-{configure,build,tests}.log`，
JUnit 为 `build/native-release-user/ctest-release.xml`。

首次发布 CI 的跨平台取证：

- vcpkg-cache 0.1.3 的 warm-up manifest 只在 Linux/Windows 预装 libpq。
  macOS/Android 必须在恢复阶段按本项目 manifest 显式安装，不能在 configure
  时借用系统 PostgreSQL 或跳过驱动。host triplet 按宿主 RID 明确选择。
- Linux 静态 SQLite 的 FTS5 对象依赖 libm；CMake 内置 FindSQLite3 的原始
  库路径不带完整依赖闭包。统一消费发布包的
  `unofficial::sqlite3::sqlite3` 导出 target，由生产者记录系统链接依赖。
- MSVC `/WX` 会把断言参数内复合字面量引起的 C4189 当作失败；边界测试改用
  具名的 counted view，保留嵌入 NUL 断言，不关闭警告。
- 上述修复后本地 llvm-mingw 正式 CTest 再次 92/92 通过；远端按相同正式流水线
  重新执行全部平台，失败即阻止打包和发布。
- 第二轮 CI 确认 Windows MSVC 的完整构建、正式测试和 SDK 暂存通过。Unix
  静态 libpq 还需 `pgcommon`、`pgport` 及系统库；根 CMake 使用选定安装目录
  内 `libpq.pc` 的静态导出元数据提供现有 `PostgreSQL::PostgreSQL` 契约，
  不借用宿主 PostgreSQL，也不复制 vcpkg wrapper 的库列表。
- Android NDK 27 的最终共享库显式链接 16 KiB 最大页大小，SDK 暂存对正式
  install manifest 内的 ELF 实际 LOAD segment 做对齐验收；这不代表设备运行通过。
- 第三轮 CI 的 Android 完整构建、install 和对齐暂存通过；Linux x64/ARM64
  完整构建通过，均为 86/87 项测试通过。剩余 CLI fixture 的临时文件前缀
  包含 `drivers/mysql` 中的斜杠，Unix mkstemp 将其解释为不存在的目录。
  文件名前缀改为 `dbtool-drivers-mysql-cli`，驱动 ID 与 CLI 参数保持不变。

## 发布 CI 的配置边界

- `setup-vcpkg-curl-cache` 在 CMake configure 之前解析 manifest；应用 overlay
  必须声明在 `vcpkg-configuration.json`，只写在 CMake preset 中会导致 CI
  报 `baseline does not contain an entry for port lexilla`。
- 链式加载 NDK `android.toolchain.cmake` 时使用其 `ANDROID_ABI`、
  `ANDROID_PLATFORM` 和 `ANDROID_STL` 输入。只设置 CMake 原生 Android
  变量可能仍按 NDK 默认 32 位 ABI 探测，继而拒绝已恢复的 64 位 SDK。
- PostgreSQL E2E fixture 只依赖公开 ORM 入口，错误输出通过公开结构和
  `fmt_text` 写入；不能依赖没有公开声明的 `orm_error_set`。
- 使用 `IPPROTO_TCP` 的 POSIX socket 适配器显式包含 `netinet/in.h`；
  glibc 的间接 include 会掩盖缺失，Android Bionic 不提供该间接声明。

## Redis / MySQL 协议扫描

- 短 RESP 回复和密集参数 SQL 不能为每个片段都进入外部向量函数。
  本次基准确认短片段的调用成本会抵消收益；短片段先就地扫描，长片段再批量处理。
  采用 `msvc-benchmark-user` 的正式 CTest 基准验证，具体数据和命令见 README。
- SaltsBase 0.1.5 的 `simd_reduce(..., SALTS_SIMD_REDUCE_BITMASK, ...)`
  使用数值 lane 描述符（此处 `simd_u8x16`），不能传 `simd_b8x16`；后者返回失败。
  失败直接向上传播，不切换备用实现。
- `tstr_new_len(NULL, n)` 会初始化存储。Redis 命令用 `tstr_new` +
  `tstr_reserve`，直接写入容量后再 `tstr_set_len_checked`，避免额外初始化大 payload。
- SQL 参数索引缩短后，后续输入和输出可能重叠。批量输出使用 `memmove`，
  保留原地改写；正式测试覆盖先删除索引、再复制长字符串与注释的场景。
- Windows 测量中出现过单批次数十毫秒的调度停顿，固定 CPU 也可能放大干扰。
  本次结果采用默认调度、三轮交替基线与优化版，每轮 200 × 1,024 次操作；
  原始日志与汇总保留在 `build/performance-{baseline,optimized}-*.log`
  和 `build/performance-comparison.json`。不把协议 CPU 基准写成数据库端到端吞吐。

## SaltsUtils 0.1.5 与 Crypto 依赖边界（2026-11-17）

- `.env` 只更新已有的 SaltsUtils 版本和根目录，选择已校验的正式 0.1.5
  LLVM-MinGW SDK；`.env.example` 同步版本。SDK 恢复回执在相邻 TurboRaft 的
  `build/dependencies/salts-utils-0.1.5-inputs/restore-receipt.json`，不提交 `.env`。
- 保留用户移除运行时复制框架、DriverABI 转发目标和旧 SDK 消费查找的改动。
  安装包仍需包含 `OrmTargets.cmake` 以公开 `Orm::C` / `Orm::Cpp`，
  并保留实际插件安装目录；依赖选择由消费方加载的环境负责。
- 消费端移除 GmSSL 的直接 package 查找和 target 链接，通过 `Salts::Crypto`
  使用加密能力。HIGH：当前 SaltsCNet 0.1.12 的导出接口引用
  `GmSSL::GmSSL`，包配置却未加载它。执行
  `cmake --fresh --preset native-release-user` 在 generate 阶段因此失败，
  日志为 `build/salts-utils-0.1.5-configure.log`，没有继续 build / CTest / install。
- HIGH：MySQL `mysql_native_password` 保留原协议所需的 SHA-1，当前上游尚无
  对应公开 Crypto API。直接头文件引用需随上游补齐封装后迁移，不能通过
  删除认证方式、手写摘要实现或修改已发布 SDK 绕过。

## CNet 0.1.13 / Utils 0.1.5 的环境选择（2026-11-17）

- 本地 `.env` 选择 `SALTS_CNET_VERSION=0.1.13` 与
  `SALTS_UTILS_VERSION=0.1.5`，SDK 根仍由同名 `*_ROOT` 选择；根 CMake 已经
  使用环境中的精确版本与路径做 `find_package(... EXACT ... NO_DEFAULT_PATH)`，
  本次不加入 CMake 默认版本、SDK 路径或隐式 `.env` 读取。
- CNet 原始 LLVM-MinGW SDK 取自正式发布的 `windows-x64` 资产，SHA-256 为
  `4c6183da4e04fd7c51113114f8449ccd156d5328ed26c907746384f8146b24c8`。
  发布清单、SHA256SUMS、资产大小、内嵌 SDK 清单和精确源码生产者
  [CI 44074223743](https://github.com/qigao/salts-cnet/actions/runs/44074223743)
  均已核对。版本独立目录为
  `build/dependencies/salts-cnet-0.1.13-windows-x64-4c6183da4e04`，回执保存在该目录。
- Utils 继续使用 `.env` 已选中的相邻 TurboRaft 正式 0.1.5 LLVM-MinGW SDK；
  再次核对原始 TAR 与发布清单 SHA-256、源码、profile 和生产者回执。
  SDK TAR 摘要为 `314ab3009235c1e9a15c62f460f4edc0aa66c47eab63658cb58ea5a6b91549de`。
- `.env.example` 补齐 SDK/生成工具根目录示例，README 同步版本、共享 Crypto
  运行库要求及父环境加载方式。保留用户已暂存的 CI helper 删除和依赖锁迁移。
  GitHub variables 当前仍为 CNet 0.1.12 / Utils 0.1.4，沿用此前约定，在代码合入时
  同步为 0.1.13 / 0.1.5，不提前改变远端构建环境。
- `cmake --fresh --preset native-release-user` 配置与生成通过，消除了旧 CNet
  导出接口要求 `GmSSL::GmSSL` 的问题。完整
  `cmake --build --preset native-release-user` 在
  `drivers/mysql/auth/auth.c:4` 失败：`gmssl/sha1.h` 不再由新 SDK 暴露。
  CNet 0.1.13 只导出共享 `Salts::Crypto`，没有公开 SHA-1 API；已有 MySQL
  `mysql_native_password` 仍直接调用该后端。HIGH：需确定上游公开 SHA-1 API
  或 MySQL 独立后端依赖的方向，不能通过删除认证能力或回退 SDK 掩盖。
  本轮未继续 CTest / install。日志为 `build/cnet-0.1.13-{configure,build}.log`。
- 补充核对用户指定的 `../salts-core/vendor`：当前 libecc 编译范围只有
  SHA-256/384/512 和 SHAKE256，Monocypher 不提供 SHA-1，不能用私有 vendor
  头文件替换 MySQL 的引用。本地上游在 v0.1.13 之后的提交 `1640e94`
  新增了公开 `crypto/symmetric.h` 与
  `salts_crypto_digest(SALTS_CRYPTO_SHA1, ...)`，内部委托 GmSSL，已有正式
  SHA-1 向量测试源码。该 API 尚不在本次选择的 0.1.13 SDK 中；待包含此提交
  的正式 SDK 发布后，可通过 `.env` 选择并迁移 MySQL，保持消费方只依赖
  `Salts::Crypto`。本次仅核对源码，没有将未发布接口写入 TurboDB。

## Crypto 公开接口扩展与 MySQL 接入（2026-11-17）

- 用户授权继续实现后，在相邻 `salts-core` 的既有 Crypto owner 中增加
  通用流式 Digest/HMAC、HKDF、AES-CBC/CTR、RSA-PSS salt/OAEP label、
  DER/PEM 导出及有迭代上限的加密 PKCS8 导入导出。API/生命周期及依赖限制
  见该仓库 `crypto/README.md` 和公开头文件。当前源版本为 0.1.14，正式
  0.1.13 SDK 不含这些接口；未改写已发布 SDK，也未引入直接 GmSSL 链接。
- MySQL 的 SHA-1 改用 `salts_crypto_digest`，失败沿用 INVALID 结果，
  native-password 与 caching-SHA2 的临时摘要缓冲区统一清理。
  正式边界测试中的独立协议向量保持通过，`drivers/mysql` ID 不变。
- 相邻 Crypto 完整 LLVM-MinGW build、101/101 正式 CTest 和 install 通过。
  本仓库显式在本次验证的父进程设置：
  `SALTS_CNET_VERSION=0.1.14`、
  `SALTS_CNET_ROOT=C:/projects/cpp/turbonet/salts-core/build/native-release-user/stage`，
  其余构建输入来自本地 `.env`。随后正式
  `cmake --fresh --preset native-release-user`、完整 build、
  `./cmake/WithVs.cmd ctest --preset native-release-user -LE e2e
  --output-on-failure --output-junit ctest-crypto-candidate.xml` 和
  `cmake --build --preset install-native-release-user` 均通过；CTest 为 92/92。
  日志为 `build/crypto-candidate-{configure,build,ctest,install}.log`。
- 首轮 90/92 的两项 MySQL Plugin 加载失败来自共享运行库部署。
  CMeta 的绝对路径 loader 使用 DLL_LOAD_DIR | DEFAULT_DIRS，普通 PATH
  不属于其信任源。明确将所选候选 SDK 的 `cnet.dll` / `salts_crypto.dll`
  部署到正式构建的应用目录后，两项测试及完整 92 项测试通过。
  原有文件与部署回执保存在 `build/crypto-candidate-runtime-backup/`。
  未恢复用户删除的自动运行库复制框架，未扩大插件 DLL 搜索策略。
- 本地 `.env` 仍选择正式 CNet 0.1.13 / Utils 0.1.5；本次候选版本/路径仅用于
  明确的源码集成验证。正式使用新接口仍需发布匹配 SDK 并同时更新版本和根目录。
  本轮未执行外部数据库 E2E、其他平台或 sanitizer，也未发布新版本。

## 十项 CI 矩阵与 SDK TAR 发布（2026-11-18）

- 触发：旧五项矩阵调用已暂存删除的恢复/暂存 helper，发布流程仍引用已删除
  的 NuGet 项目和包测试；sanitizer presets 写入 ENABLE_ASAN/UBSAN/TSAN，
  而项目只读取 ENABLE_SANITIZER_*，会造成未启用检查的错误通过。
- 将 .github/ci/sdk-matrix.json 作为十项资格验证的唯一矩阵入口：Linux Clang
  x64/ARM64、GCC x64、macOS ARM64、Windows MSVC/LLVM-MinGW x64、
  Android x64/ARM64、Linux ASan+UBSan、TSan。补齐 ASan preset 并修正变量名，
  不新增功能开关。八项 native 执行完整 build 与正式 CTest（排除已有 e2e
  标签）；两项 Android 执行完整 build/install 与安装产物 ELF 16 KiB 检查。
- 发布经用户确认改为十个独立 SDK TAR、发布清单及 SHA256SUMS，沿用
  tag/manual/release-commit 触发，复用同一完整构建图，不再依赖 NuGet 文件。
  Studio 的构建、PE/editor 检查及原生应用 artifact 纳入同一矩阵；
  不再保留重复的 Studio workflow。
- 准备步骤核对公开发布清单、producer CI、源码 tree、大小与 SHA-256，分发
  原始 SDK/编译器和 per-triplet locked 输入。恢复使用共享 vcpkg-cache 入口，
  未恢复被删除的 Python/PowerShell helper。runner 的 canonical vcpkg
  bootstrap 与产品 manifest 端口准备使用其正常的固定来源网络输入；
  产品 configure 继续只消费准备后的 prefix，不加载 vcpkg toolchain。
- 实际恢复发现两种合法上游结构：Utils 0.1.5 为 annotated tag，须先解引用
  到 commit 再核对 manifest；主机工具包路径为 tools/<host>，不带 payload/
  前缀（payload 是共享恢复器增加的安装外层）。CMeta 0.1.7 SDK 为静态库，
  没有 bin 目录；Windows 部署遍历所选 SDK 根的 DLL，vcpkg 只选 release bin，
  同名不同摘要立即失败，不依赖 PATH 绕过插件 loader 的信任边界。
- 已验证：actionlint、全部内联 PowerShell 语法、十项 configure/build/install/
  test preset 对应关系；Base 0.1.8、CMeta 0.1.7、Utils 0.1.5、CNet 0.1.15
  在十项配置中的 40 项 SDK 选择均通过正式清单/producer/tree/大小/摘要校验。
  Re2c/Lemon 从正式发布资产按锁恢复成功。
- 本机使用上述正式 SDK 与已准备的 vcpkg prefix：
  cmake --fresh --preset ci-llvm-mingw-x64-release-user；
  cmake --build --preset ci-llvm-mingw-x64-release-user --parallel 4；
  cmake/WithVs.cmd ctest --preset ci-llvm-mingw-x64-release-user -LE e2e；
  cmake --build --preset install-ci-llvm-mingw-x64-release-user 均通过，
  正式 CTest 为 92/92。实际执行 workflow 的 Windows runtime 部署、Studio
  PE 检查和 SDK TAR 归档步骤，核对 provenance、CMake package 与许可证。
  日志在 build/workflow-review/；.env 的机器设置及 SDK 选择未改写。
- 未验证：新 runner 上的完整 dependency bootstrap、其他九项实际构建、
  sanitizer 运行、Android 设备、外部 DB E2E、远端打包/发布。合入时同步
  GitHub variables 为所选 CNet 0.1.15 / Utils 0.1.5，沿用不提前影响旧代码
  的约定；本轮未推送、打 tag 或发布 TurboDB。

## 本地 CNet SDK 仍为 0.1.13 的缺头文件错误（2026-11-18）

- 触发：drivers/mysql/auth/auth.c 包含 crypto/symmetric.h 时编译失败。
  .env 和 llvm-mingw-x64-release-user 的 SaltsCNet_DIR / compile_commands.json
  均仍指向 0.1.13；此前 0.1.15 验证使用进程级覆盖，并未改变本地选择。
  MySQL target 已正确链接 Salts::Crypto，不能通过追加源码目录或直接链接
  GmSSL 修复 SDK 版本不匹配。
- 已按正式发布清单、恢复回执、原始 TAR 大小/SHA-256 校验本地 0.1.15 SDK，
  并逐文件核对 73 个安装文件与原始归档。只更新 .env 的 SALTS_CNET_VERSION
  和 SALTS_CNET_ROOT，其余机器设置与凭据保留，.env 仍被 Git 忽略。
- 根 CMake 在配置边界声明 API 下限 0.1.14，旧 SDK 明确失败并提示同步版本、
  根目录及 --fresh；该下限不替代环境选择的精确版本。公开 v0.1.14 头文件
  已包含本次 MySQL 使用的 SHA-1 digest / secret-clear API。
- 正式验证：0.1.13 的 llvm-mingw-x64-release-user configure 按预期失败；
  加载更新后的 .env 后，该 preset 的 --fresh configure 与完整 build 通过；
  ci-llvm-mingw-x64-release-user 的 --fresh configure、完整 build 和
  cmake/WithVs.cmd ctest --preset ci-llvm-mingw-x64-release-user -LE e2e 通过，
  为 92/92。日志为 build/crypto-header-*.log，JUnit 为
  build/ci-llvm-mingw-x64-release-user/ctest-crypto-header.xml。
- 一次正向 configure 曾在编译器探测阶段报告 CMAKE_C_COMPILER not set；
  失败日志产生后，同目录 CMakeCache.txt 与 build.ninja 又继续更新。
  推论：存在编辑器等外部配置任务并发操作同一构建目录；未更换工具链或
  屏蔽探测。无并发任务时单独完成正向 configure/build。原失败日志保留在
  build/crypto-header-concurrent-configure.log，不能将其归因为 Crypto 头文件。

## 首次推送后 CI 仍使用旧变量与 Windows 路径错误（2026-11-18）

- 事实：ecff5e8 的 push run 44128210288 创建于 16:39:16Z；
  SALTS_CNET_VERSION / SALTS_UTILS_VERSION 分别在 16:39:19Z / 16:39:22Z
  才更新。prepare 日志明确选择 CNet 0.1.12 / Utils 0.1.4，并生成对应的
  原始 SDK 输入，后续 configure 因 API 最低版本 0.1.14 正确失败。
  当前 repository variables 已为 0.1.15 / 0.1.5，修改变量不改变该旧 run
  已固定的环境和准备产物。SDK 升级应先同步变量再触发 CI；若先推送，
  同步后须启动完整的新 run，不能只重用旧 prepare 的 artifact。
- 同一 run 的 LLVM-MinGW lane 在资源编译器探测阶段更早失败：
  setup-llvm-mingw 返回合法 Windows 原生路径 D:\a\_temp\...，preset 将
  CMAKE_RC_COMPILER 当作未标明类型的字符串传入，生成的 CMakeRCCompiler.cmake
  把反斜杠解释为转义。此问题独立于 CNet 版本。
- 将 LLVM-MinGW 的 C/C++、AR、RANLIB、RC 路径声明为 FILEPATH cache 值，
  由 CMake 正常规范化路径，不新增路径猜测、工具链切换或 SDK 备用来源。
  用本机 LLVM_MINGW_ROOT=C:\tools\llvm-mingw 在正式 CI preset 中复现
  Invalid character escape；修正后同一反斜杠输入的 --fresh configure、
  完整 build、正式 CTest 92/92 通过。日志为 build/ci-backslash-*.log。
- 推送修正前再次核对远端 CNet 0.1.15 / Utils 0.1.5，重新触发完整十项
  资格验证；远端结果以后续实际 run 为准，不把本机或旧 run 的结果视为通过。

## 合并 CI 入口并移除自动发布（2026-11-18）

- 按用户本轮清理决定，删除独立 native-sdk-release.yml；将
  driver-sdk-package.yml 包装入口与 native-sdk.yml 复用流程合并为唯一
  .github/workflows/ci.yml。此决定取代前面关于自动发布十个 TAR 的计划。
  保留 PR/master push/manual dispatch、十项矩阵、完整构建/正式 CTest、
  Android ELF 检查、Studio PE 检查及 SDK/Studio/test artifacts；
  移除 release-commit 跳过逻辑、workflow_call 版本参数和自动 tag/release/package
  发布。发布改为手动，历史 release 与 run 记录不删除。
- 05e6442 的 run 44129844126 已明确使用 CNet 0.1.15 / Utils 0.1.5。
  Linux Clang x64/ARM64、GCC x64、两项 Windows、两项 Android 共七项已通过。
  两项 Clang sanitizer 在 turbo_orm.so 链接阶段因 -z defs 拒绝 sanitizer
  runtime imports 而失败；这与旧 SDK 选择已无关。
- Clang 的 sanitizer runtime 由最终 executable 提供，符合
  https://clang.llvm.org/docs/AddressSanitizer.html#usage。Sanitizers.cmake
  派生当前编译器/runtime 链接事实，仅在 Clang instrumentation 模式下
  省略 ORM core / MySQL module 的 -z defs；普通生产 Linux 保持严格闭包，
  MySQL 的 --exclude-libs,ALL 保留，不关闭 sanitizer 或放宽运行时错误。
- 本地检查通过：唯一 workflow 的 actionlint、18 个 PowerShell 步骤语法、
  十项矩阵 / 八项 native test lane；使用反斜杠 LLVM_MINGW_ROOT 的正式 CI
  preset --fresh configure、完整 build、CTest 92/92 通过。日志为
  build/ci-cleanup-*.log。Sanitizer 链接和其他平台的最终结果需以本次新 CI
  run 为准；旧失败日志保留，不将旧 run 的部分通过写为十项全部通过。

## Sanitizer 运行时发现的字节、计时与测试线程问题（2026-11-18）

- e002db9 的单一 CI run 44132212499 已有全部八项普通平台通过，Clang
  sanitizer 的完整 build 也已通过；正式 CTest 暴露以下四个既有问题：
  lexer 的 signed char 隐式转 unsigned byte、ORM enum 掩码隐式转 unsigned、
  Redis 计时器回绕减法，以及 Redis pool 测试线程借用 listener 时主线程改写它。
- SQL lexer 在函数内以 unsigned char 游标读取同一份不可变输入，返回时转换
  为既有 char 游标，长度/偏移仍是原始字节数，文档所有权与 NUL 边界不变。
  正式 dialect_test 增加两种方言的 UTF-8 标识符 span 回归。
- ORM cleanup 掩码显式转为 unsigned，再执行按位取反；接受的请求位及
  cancel/destroy 生命周期语义不变。
- Redis 现有 mock 已明确测试单次 UINT64 clock wrap。用私有 elapsed helper
  分别计算非回绕/回绕差值，保证中间算术可表示，保留既有超时语义，不改为
  饱和或重置 deadline。用于 publisher idle、runtime idle、forget-socket wait。
- Redis pool 测试协议：主线程创建并持有 listener，worker 借用到 join；
  accepted/commands 只由 worker 写，join 后主线程读取。将 listener 的关闭和
  INVALID 写入移到 join/destroy 后，避免改写仍被 worker 借用的字段。
  没有增加共享 stop flag、原子变量或新的同步框架。
- 本地正式完整 build 与 CTest 92/92 通过，日志为
  build/ci-sanitizer-fixes-{build,ctest}.log；sanitizer 的实际运行以新 CI 为准。

## Slate SDK 清理

- SDK 开发组件使用 Slate package 与 pkg-config 元数据。Salts 版本检查使用 CI 已生成的 `sdk-restore-receipt.json`，并保留 MySQL 的 SaltsCNet 0.1.14 下限。已归档的 `tidessql/` 保留源码与测试数据。Windows LLVM-MinGW 完整 `tests-mingw` 构建通过，`--label local` 的 92 项测试通过，SDK 安装未包含 TurboDB 的旧消费配置。

## Slate 包依赖导出（2026-12-04）

- TurboDB 改用 Slate 0.1.26。SaltsBase、CMeta、SaltsUtils 和 SaltsCNet
  从已发布 SDK 的 `pkg.json` 导入，SQLite 和 libpq 由 vcpkg provider 解析。
  Tedis 和 ORM 的 SDK 开启 `install.packageDeps`，按发布包名和精确版本引用
  上游。旧版导出将上游 DLL 写入两个包的 `runtimeBins`，与消费者直接导入
  同一份 Salts SDK 时产生运行时暂存冲突。
- LLVM-MinGW 和 Android 的编译器运行库与 SaltsBase 包使用同一个 SDK
  路径。Studio 的 Scintilla 和 Lexilla 静态链接编译器运行库，其独立
  编译配置直接复用平台清单并移除该工具链的运行库暂存项。
- Windows x64 使用 `tests-mingw` preset，依次运行 `slate doctor`、
  `slate build`、`slate test --label local` 和
  `slate install --components runtime,dev,symbols`。本地测试通过 92 项，
  七个包的 CI 元数据检查通过，安装保留 SaltsBase 和 SaltsCNet 的许可材料。
- 用 Slate 的严格 provider 实现 `449a14a` 在 TurboWasm 现有 `tests`
  preset 中通过 Tedis 和 ORM 的 `pkg.json` 导入本地安装产物。Windows x64
  完整构建、`slate test --label native` 的 248 项测试以及
  `slate install --components runtime,dev` 均通过。日志位于
  `build/turbowasm-package-deps-{build,tests,install}.log`。
  其他平台和外部数据库服务测试尚待 CI 验证。

## CNet 0.1.30 发布清单校验（2026-12-12）

- 若准备 SDK 时出现 `CNet release manifest identity/composition mismatch`，
  检查 CNet 生产者使用的 vcpkg-cache 来源。0.1.29 记录 `cache_version`，
  0.1.30 的 [生产流程](https://github.com/qigao/salts-cnet/blob/v0.1.30/.github/workflows/ci.yml)
  记录基础设施提交 `cache_source`。该提交与 TurboDB 选择的预装包版本分别校验。
- CI 在 qigao/vcpkg-cache 核实提交，并核对每个平台 SDK 的内嵌清单。
  本地执行准备步骤，8 个平台的 32 个 SDK 归档校验通过。Windows x64
  的四个归档与 CHttp 0.2.5 记录的 SHA-256 一致。
- Slate 0.1.26 的 `tests-mingw` 完整构建、92 项 `local` 测试、安装与
  7 个包的元数据检查通过。将检查所期望的 CNet 版本改为 0.1.29 后，
  校验按预期拒绝了引用 0.1.30 的 MySQL 包。

## Redis 取消时的发送和关闭顺序（2026-12-12）

- [CI 48992579413](https://github.com/qigao/turbodb/actions/runs/48992579413)
  中 Linux x64 重连测试接受了两条连接，但只收到一条命令。CONNECT 的
  ACK 可以先于暂存的 SEND，运行时空闲不能证明发送完成。测试沿 Publisher
  的 WAIT 继续推进，确认进入 `REDIS_COMMAND_REPLY_UNKNOWN` 后再取消。
- Windows x64 的部分回复取消测试在销毁运行时时返回 `SALTS_EBUSY`。
  IOCP 完成回调唤醒驱动后，驱动可能先于回调退出。所有 Publisher 分离后，
  先用 backend shutdown 等待工作线程退出，保留 backend 存储和执行器，
  待桥接 Actor 销毁后再释放二者。保留原有忙状态检查和错误传播。
- 本地 Windows x64 的 `tests-mingw` 预设下，`test_redis_pool` 和
  `test_redis_cflow` 各连续运行 10 次通过。
