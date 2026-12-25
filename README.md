# UP366 作业中心（C++20 + `frevlm/libpg` + React）

开源仓库 `frevlm/realmup366` 提供天学网（UP366）作业浏览、按需拉取与多格式导出。线上实例 `up366.revlm.com` 经 Cloudflare Proxy 提供服务，应用自身负责用户认证。

- **访问地址**：`https://up366.revlm.com/`
- **后端**：C++20（`frevlm/libpg` v0.4.0 + `cpp-httplib` + `nlohmann/json` + PostgreSQL 18），`systemd` 守护进程 `up366-service`
- **前端**：React + Vite 构建的静态 SPA，由 Nginx 提供并反代 `/api/` 至 `127.0.0.1:18366`
- **按需拉取**：后端通过 libcurl 查询已完成作业和拉取所选作业详情，部署流程关闭旧的小时级采集定时器

## `frevlm/libpg` 特性
- **`pg::migrate`**：启动时自动执行迁移（含 `0006_accounts.sql`），通过 advisory lock 与 SHA-256 校验记账于 `libpg.migrations`
- **`pg_tablegen`**：CI 针对真实 PostgreSQL 18 生成强类型 `db_tables.hpp` / `db_queries.hpp`，配合零手写 SQL 护栏校验 `backend/src/db.cpp`
- **`pg::pool` + `pool::transact`**：连接池与事务重试，连接池状态通过 `/api/health` 与 `/api/overview` 暴露
- **`pg::insert_all`**：导入报告时通过二进制 `COPY` 批量写入题目
- **`pg::writeback` + `pg::posting`**：浏览/导出计数与审计事件在后台写回线程批量提交，指标暴露在 `/api/health` 与 `/api/overview`

## 目录结构
```text
backend/
  CMakeLists.txt    # FetchContent 引入 frevlm/libpg v0.4.0
  db/               # 数据库迁移与带类型的查询定义
  src/              # HTTP 服务、libpg 封装、题型格式化与导出器
collector/
  src/              # UP366 请求、报告 XML 解析和独立采集工具
  tests/            # 使用合成题目数据的解析测试
frontend/
  src/
    App.jsx         # 作业列表、天学网按需拉取和作业详情
    api.js          # API 封装，使用本站会话 Cookie
    collector.js    # 一键书签 / Console 同步脚本生成器
    components/     # 手动导入与统计导出
deploy/
  up366-service.service
  up366-collector.service
  up366-collector.timer
  nginx-up366.revlm.com.conf
.github/workflows/
  release.yml       # 代码生成、构建、冒烟测试、打包与二进制发布
```

## API 概览
- `POST /api/account/register, POST /api/account/login` — 用 username 和 password 注册或登录
- `GET  /api/account` — 查看当前用户与天学网绑定状态
- `POST /api/account/up366` — 核验并绑定天学网 Cookie，或更新同一 UID 的会话
- `POST /api/account/logout` — 注销本站会话
- `GET  /api/health` — 运行状态，认证后返回连接池与 writeback 指标
- `GET  /api/overview` — 仪表盘聚合数据（统计、题型分布、同步历史、产出文件列表）
- `GET  /api/reports?q=&limit=&offset=` — 已保存作业列表
- `GET  /api/up366/courses` — 天学网课程列表
- `GET  /api/up366/assignments?courseId=&limit=&offset=` — 选中课程的已完成作业摘要
- `POST /api/up366/assignments/import?courseId=&studyTaskId=` — 打开一份作业，按需拉取或复用有效缓存，并返回报告 ID
- `POST /api/reports` — 入库/更新结构化报告 JSON（按 `sourceKey` 去重）
- `POST /api/reports/import-html` — 导入报告页 HTML，由后端解析入库
- `GET  /api/reports/:id` — 获取完整报告详情
- `PATCH /api/reports/:id` — 更新标题、标签、备注
- `DELETE /api/reports/:id` — 删除报告
- `GET  /api/reports/:id/export?format=md|html|json|tsv&scope=all|wrong&answers=1|0&my=1|0&meta=1|0` — 单报告导出
- `GET  /api/questions?kind=&wrong=&q=&limit=&offset=` — 格式化题目筛选
- `GET  /api/questions/wrong?kind=&q=&limit=&offset=` — 跨报告错题查询
- `GET  /api/sync/keys` — 已同步 `sourceKey` 列表
- `POST /api/sync/progress` — 上报/更新同步进度
- `GET  /api/exports` — 自动产出文件列表（`formatted_all.*`、`wrong-book.*`、`kind_<type>.*`）
- `GET  /api/exports/formatted?format=json|md|html|tsv&kind=&wrong=0|1&q=` — 导出所有符合筛选条件的题目
- `GET  /api/exports/wrong-book?format=md|html|tsv` — 下载错题总集
- `GET  /api/exports/file/:name` — 下载自动产出文件（带路径穿越校验）
- `POST /api/admin/flush` — 刷新 `pg::writeback` 缓存
- `POST /api/admin/reformat` — 重新格式化全部题目并重建导出文件

## CI/CD 与部署
推送 `main` 或标签 `v*` 会触发 [`.github/workflows/release.yml`](./.github/workflows/release.yml)：
1. 启动 PostgreSQL 18 服务，合并迁移后执行 `pg_tablegen` 与零手写 SQL 护栏检查，编译 C++20 服务端；
2. 运行冒烟测试（健康检查、非法 ID `400`、路径穿越 `404`、入库、`overview`、`sync/progress`、`reformat`、`exports`、`writeback` flush、`PATCH`、`DELETE`）；
3. 构建 React + Vite 前端；
4. 打包 `bin/up366-server`、`bin/up366-collector`、`dist/` 与 `deploy/`，生成二进制发布包及其 SHA-256 校验文件；
5. 通过 SSH 上传至远端 `mktemp -d` 临时目录，校验 SHA-256，再校验 Nginx 配置。保留 `up366-server.prev`、`dist.prev` 和部署期间使用的配置备份。发布阶段失败时恢复已有版本及配置。

GitHub Secrets：`DEPLOY_HOST`、`DEPLOY_USER`、`DEPLOY_SSH_KEY`，以及可选的 `DEPLOY_KNOWN_HOSTS`（未配置时回退至 `ssh-keyscan`）。

## 按需拉取作业

1. 在本站注册并登录。用户名采用 3–32 位字母、数字或下划线，密码采用 12–128 字节。
2. 在 [天学网学生端](https://student.up366.cn/) 登录自己的账号。打开浏览器开发者工具的「网络」面板并刷新，找到发往 `user-api.up366.cn` 的 `currentuser` 请求。
3. 在本站的绑定表单中粘贴该请求标头中的 Cookie 值。后端向天学网核验 UID，每个 UID 可绑定一个本站账号。天学网会话过期后，使用「更新天学网会话」提交同一 UID 的新 Cookie。

绑定后首页显示该账号的课程和已完成作业，每页 20 份。点击「查看作业」才会读取试卷详情，可查看错题并导出当前作业。缓存按本站账号区分，有效期为 7 天。重复查看会复用有效缓存。

## 鉴权与上线

本站会话使用 `Secure`、`HttpOnly` Cookie，7 天后过期。登录、绑定、注销及按需导入的 POST 接口需要请求头 `X-UP366-Request: 1`。天学网 Cookie 加密保存在数据库中。

旧版手动导入、管理和批量导出接口继续使用 `X-API-Key` 或 `Authorization: Bearer <key>`。旧报告由这些接口管理。普通登录用户可查看和导出自己按需拉取的单份报告。`/api/health` 可匿名探活，详细统计需要管理密钥。

服务端需要 PostgreSQL、libcurl 和 libsodium。Ubuntu 24.04 的运行包为 `libcurl4t64` 和 `libsodium23`。部署时继续从 `/opt/up366/env` 读取 `UP366_PG_DSN` 和 `UP366_API_KEY`。GitHub Actions 首次部署会生成 `/opt/up366/account.env`，并以 `0600` 权限保存 32 字节加密密钥。手动部署时使用 `openssl rand -hex 32` 生成 `UP366_COOKIE_KEY` 并保存到该文件。升级和恢复数据库时使用同一把密钥。

部署新版本后，先验证本站的注册、登录、绑定和报告隔离，再移除 `up366.revlm.com` 对应的 Cloudflare Access 应用。Cloudflare DNS 代理和 HTTPS 继续提供服务。旧采集定时器由部署流程关闭，按需拉取使用各用户绑定的会话。
