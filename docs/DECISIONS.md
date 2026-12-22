# 设计决策

每条只记「选了什么、为什么、代价是什么」。按主题分组,不按时间排序。

## 错误处理

**业务失败统一返回 `Result<T>`,不靠异常传递。**

工具参数来自模型、响应对端,形状都不可信。异常会把「对端返回脏数据」和
「本程序写错了」混成同一条路径,而且跨越回调、线程边界时不可控。
代价:每个调用点都要显式判 `if (!r)`,没有链式写法;第三方库异常在封装层捕获。

**失败分类用 `Err` 而不是错误码字符串。**
上层要能区分「重试有用」(RateLimit / Server / Transport)和「重试没用」
(Auth / Unsupported / ToolFailed),字符串做不到。

**`Err::ToolFailed` 与协议错误不重叠。**
工具内部调协议层失败时应原样带上底层的 `Err`(key 错了就是 `Auth`),
只有工具自己的判断(参数错、文件不存在)才用 `ToolFailed`。

## 分层

**`ToolSpec` 存 `nlohmann::json` 而不是字符串。**
存文本则每次请求都要 parse 一遍,而且写错时协议层只能静默跳过。

**协议实现放在 `src/adapter/openai/`,不暴露到 `include/`。**
`src` 是 PRIVATE include,库外 include 不到,「协议长什么样」出不了适配层;
外部只用 `IChat` / `IImageGen`。

## 工具

**工具定义不可变,共享 `shared_ptr<const ToolEntry>`。**
MCP 每次刷新产出新的一批,旧的仍被尚未重建的实例持有,`shared_ptr` 负责生命周期。
代价:注册后不能改,要改只能换一份。

**工具表归 Agent 所有,不是单例。**
单例做不到让 server 停用后它的工具自然消失;
拼装方式见 [ARCHITECTURE.md](ARCHITECTURE.md)。

**`ToolContext` 不进 `Tools` 成员。**
取消、超时、模型和回调都是每次调用的环境,混进成员就得执行前刷一遍,还容易漏。

**`detail` 不带 `"错误:"` 前缀,由 Agent 统一加。**
前缀是给模型看的协议约定,散在各处拼会让「成功还是失败」既存在于 `Err` 又编码进文本,
两套判断必然分叉。

**图片生成输出固定 png。**
请求里恒发 `output_format=png`,落盘也只认 `.png`。可配的格式只会让「这个文件到底是什么」
变成运行期才知道的事。

**全程序只支持 png。**
stb 只编 png 解码器(`STBI_ONLY_PNG`),写只走 png 编码器;
扩展名判断走 `image_format::is_png_path`,内容由 `Image::load` / `read_size` 校验。
能力边界就是代码边界 —— 不为基本用不到的格式留分支和兜底。

**图片写盘不落中间文件。**
`commit` 直接 `Image::save` 到目标路径，不产生临时文件。
代价:编码过程中失败(磁盘满、进程被杀)会留下半截 png;文件被独占或只读时打不开,
反而还是安全的。

**编辑类工具就地改原图,产出新文件的工具只给文件名。**
`image_resize` 直接改写 id 指向的图,写完调 `update_size` 刷新宽高。
新文件的落点由 `FileIndex` 决定,具体路径见 [DATABASE.md](DATABASE.md);
工具只按返回的 `{id, path}` 写,自己不拼路径。

## 文件索引

**ID 按相对路径哈希,不按内容。**
`id = <清洗后的文件名主干>_<fnv1a32(rel_path) 8 位 hex>`,冲突时追加 `_2`…`_9`;帧集 ID 为 `set_<源图 id>`。
按内容哈希的话,`image_resize` 原地改图之后 ID 就变了,模型手里刚拿到的 ID 当场失效。
同内容不同路径算两个文件、两条记录 —— 合并成一条的话,改 A 的描述会连带 B。

**先登记再写盘,保证当轮可用。**
每轮开头扫一遍只能同步「外部改动」;拆帧产物或新图如果当轮不进索引,
模型就拿不到 ID,拆帧 → 拼回这条主流程直接断掉。
具体流程见 [DATABASE.md](DATABASE.md)。
代价:普通图片写盘失败会留一行 0x0 记录(下轮扫描发现文件不在就删掉);
帧集在 `load_frame_set` 校验失败时直接删除记录,不需要额外回滚。

**文件消失就删记录,连描述一起删。**
不设 `present` 软删除列。代价是用户把文件临时移走再移回,描述要重问一遍。

**扫描每次都读文件头,宽高跟着磁盘走。**
`read_size` 只读 24 字节,不做全图解码;几千张文件也就几十毫秒,
换来的是 `index_list` 里的尺寸永远和磁盘一致,模型不用为拿准确尺寸多跑一次工具。

**图片工具只接受索引 ID,不接受路径。**
帧集工具(`image_stitch` / `image_compare_frames` / `image_adjust_frames`)只接受帧集 ID。
模型看不到文件系统,`id` 由工具内部换成绝对路径。
越界校验只做在 `name` 这一侧:索引里的 `rel_path` 由 `FileIndex` 生成(扫描或登记),工具不直接拼原图路径。
`id` 查询区分大小写,模型抄错就报"找不到索引",让它重新 `index_list`。

## MCP

**`request` 返回完整报文,不把 `result` 掏出来。**
JSON-RPC 的 error 是「协议层成功、业务层失败」,和网络超时不是一类东西,
混进同一个 `Result` 就分不清该重试还是该报错。

**加载与组装分开,不缓存聚合结果。**
`tool_entries()` 现拼现给,省掉 `changed` / `m_structure` 这类脏标记 ——
手工维护的差分状态一定会漏(曾经漏过两处:reload 清位、调用失败不置脏)。
组装成本是几十个 `shared_ptr` 拷贝,一轮一次,可以忽略。

**enable / disable 只翻开关。**
不重连、不丢缓存,只决定这批工具进不进表。Failed 的 server 用 `reload()` 恢复。

**entry 只捕获 server 名和工具原名,不捕获 client 指针。**
server 停用或删除后按名调用会被拒绝,自然返回失败。捕获指针会绕过这层判断,
打到已脱管的连接上。注册名只是给模型看的,不参与路由,
所以 server 增删不会让已有工具指向错人(早先用下标做 Target,删一个就得清索引)。

## 上下文

**上下文只存纯文本。**
图片数据不进历史,只留索引 ID;体积只跟文字量有关,换协议换模型都不用重新编码历史,
也不用为「历史里有图」写第二套压缩逻辑。
压缩策略与重组顺序见 [ARCHITECTURE.md](ARCHITECTURE.md)。

## 构建与工具链

**curl 而非 httplib。** httplib 不被千问网关接受(见 CHANGELOG)。
代价:依赖变多,构建体积变大,还要额外补 Windows 证书存储(见下)。

**从 Windows ROOT store 灌证书。** curl 的 OpenSSL 后端不读系统证书存储,
只认 `CURLOPT_CAINFO` 指向的 bundle,而依赖的 OpenSSL 包里没有 `cacert.pem`。
不补这一步所有 HTTPS 都会失败在 `CURLE_PEER_FAILED_VERIFICATION`。

**第三方库路径集中逐库配置,不走系统查找。**
每个库在 `cmake/ThirdParty.cmake` 开头单独一个路径变量,可指向不同目录,也可用 `-D<库>_DIR=` 覆盖。
缺文件在 configure 阶段报出具体路径,而不是留到编译期变成一堆「无法打开源文件」。

**clang-format 版本钉死 23.1.4。**
跨版本会改变嵌套初始化列表的排版,否则会出现「本地过、CI 不过」。

**头文件尽量用前向声明,`unique_ptr` 成员配不透明析构。**
`Tools` 里的 `ToolContext`、`McpRegistry` 里的 `McpClient` 都只做前向声明,
把 `llm_client` → `adapter` 这条链挡在头文件之外。
代价:用到完整类型的地方要自己 include,不能靠传递包含蒙对。
