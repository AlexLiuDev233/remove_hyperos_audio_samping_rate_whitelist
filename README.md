# 移除 HyperOS 音频采样率白名单

一个简单的 Zygisk Next 模块，尝试使用户可自定义 HyperOS 3 高通机型音频采样率白名单

_HyperOS 居然音频采样率也要白名单，甚至只有 QQ 音乐在白名单里，这实在是太坏了，让我们把他删了_

致谢 [原始实现](https://www.coolapk1s.com/feed/71000975)，除 libaaudio_internal.so 因位于全部进程所以未进行
hook 以外，其他均已完成

# 使用方法

- 安装 [Zygisk Next](https://github.com/Dr-TSNG/ZygiskNext)
- 安装本模块并重启
- 在 /data/adb/hyperos_audio_rate_limit_whitelist.txt 中配置白名单包名 修改实时生效
- 大功告成

# 致谢

- [wxxsfxyzm](https://github.com/wxxsfxyzm) 测试/提出想法
- https://www.coolapk1s.com/feed/71000975