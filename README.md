# Sean-demo

Sean-demo 是 Windows 桌面程序。安装程序、快捷方式、窗口图标和程序版本信息使用 Sean-demo 名称。部分内部文件名沿用原项目结构，以便保持运行组件兼容。

## 功能

- Dock 图标统一圆角外观，分割线可调长度、颜色和透明度。
- 启动台支持分类整理、触摸板翻页和独立的背景材质设置。
- 多屏动态壁纸、实时时钟、天气和性能组件。
- 顶部应用通知栏。最大化或全屏时在灵动岛显示消息提示。
- 三指手势切换应用、画中画视频收起、右下角热角显示桌面。

## 安装

在 GitHub 仓库的 Releases 页面下载 `Sean-demo-Setup-1.0.2.exe`，运行安装程序。系统要求与上游 Windows 版本相同。这个发布包没有数字签名，安装时请核对下载来源和 SHA-256 校验值。

## 源码与构建

源码在 `native-rebuild/`。构建依赖和操作见 [BUILDING.md](BUILDING.md)。本仓库保留上游代码结构以便合并更新。定制功能直接集成在源码中，`native-rebuild/packaging/SeanDemoSetup.iss` 是发布安装脚本，`stage-sean-demo.py` 会从本地已验证的运行目录整理分发文件并排除用户设置及壁纸目录。

## 许可与来源

本项目修改自 [HLoongDev/Lumedesktop](https://github.com/HLoongDev/Lumedesktop)，2026 年发布 Sean-demo 修改版。上游作者的版权属于原作者。源码依 [AGPL-3.0](LICENSE) 提供。本分支的修改也按 AGPL-3.0 发布。上游名称、商标和图标不属于本分支。第三方组件许可见 [THIRD-PARTY.md](THIRD-PARTY.md)。
