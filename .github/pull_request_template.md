## 变更摘要

<!-- 简要说明本次 PR 解决的问题、新增的功能或重构内容 -->

## 变更范围

- [ ] `mac-bridge`（Python 后台服务 / Node.js `ncm-api`）
- [ ] `mac-bridge/macos-app`（原生 macOS 菜单栏应用）
- [ ] `firmware`（reTerminal Sticky ESP32-S3 固件）
- [ ] `protocol`（通信协议 / 墨水屏帧格式）
- [ ] `docs` / `.github`（文档、打包或 CI/CD 配置）

## 验证记录

- [ ] Python / Node.js 单元测试通过（`pytest`、`node --test`）
- [ ] Swift 核心单元测试通过（`swift run PaperCrateCoreTestRunner` / `swift test`）
- [ ] 固件主机 C99 单测通过（`test_posture_fsm`、`test_mini_json`）
- [ ] ESP-IDF 固件编译通过（`idf.py set-target esp32s3 && idf.py build`）或本地真机验证通过

## 注意事项 / 破坏性变更

<!-- 若涉及协议变更、配置迁移或硬件兼容说明，请在此补充；无则填“无” -->
无
