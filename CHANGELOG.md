编号:1
日期:2026/10/21
改动:修改Message定义,加入图片和音频数据字段
代价:不支持多模态输出.

编号:2
日期:2026/11/5
改动:把httplib库改为curl库.原有的httplib不被千问网关支持
代价:依赖变多，构建体积变大

编号3：
日期:2026/11/18
改动:删除原有的本地小模型抠图工具,同时移除onnxruntime库
代价:不再支持原生复杂抠图功能

编号:4
日期:2026/11/20
改动:删除image_stitcher.hpp/cpp，相关实现移到image/sprite.hpp/cpp里。
代价:目前没有.

编号:5
日期:2026/11/21
改动:加入思考过程流式输出。http 层加逐块回调,adapter 新增 SSE 增量解析,
主代理边收边打 reasoning_content;正文仍然攒完随 ChatResponse 返回。
代价:需要 config.json 里给模型显式开 stream 才生效;模型不返回思考过程就什么都
看不到,只是白走一遍 SSE 解析。