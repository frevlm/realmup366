# UP366 自动采集与格式化中心（C++20 + `frevlm/libpg` + React）

开源仓库 `frevlm/realmup366`：天学网（UP366）题目入库、题型格式化、同步进度监控与多格式导出服务。线上实例 `up366.revlm.com` 经 Cloudflare Proxy 提供服务，并受 Cloudflare Access 保护。

- **访问地址**：`https://up366.revlm.com/`（受 Cloudflare Access 保护）
- **后端**：C++20（`frevlm/libpg` v0.4.0 + `cpp-httplib` + `nlohmann/json` + PostgreSQL 18），`systemd` 守护进程 `up366-service`
- **前端**：React + Vite 构建的静态 SPA，由 Nginx 提供并反代 `/api/` 至 `127.0.0.1:18366`

## `frevlm/libpg` 特性
- **`pg::migrate`**：启动时自动执行迁移（`schema.sql`、`0002_system_stats.sql`、`0003_sync_progress.sql`、`0004_hardening.sql`），通过 advisory lock 与 SHA-256 校验记账于 `libpg.migrations`
- **`pg_tablegen`**：CI 针对真实 PostgreSQL 18 生成强类型 `db_tables.hpp` / `db_queries.hpp`，配合零手写 SQL 护栏校验 `backend/src/db.cpp`
- **`pg::pool` + `pool::transact`**：连接池与事务重试，连接池状态通过 `/api/health` 与 `/api/overview` 暴露
- **`pg::insert_all`**：导入报告时通过二进制 `COPY` 批量写入题目
- **`pg::writeback` + `pg::posting`**：浏览/导出计数与审计事件在后台写回线程批量提交，指标暴露在 `/api/health` 与 `/api/overview`

## 目录结构
```text
backend/
  CMakeLists.txt    # FetchContent 引入 frevlm/libpg v0.4.0
  db/               # schema.sql、0002_system_stats.sql、0003_sync_progress.sql、0004_hardening.sql、queries.sql
  src/              # HTTP 服务、libpg 封装、题型格式化与导出器
frontend/
  src/
    App.jsx         # 进度与题型总览仪表盘（含重格式化与按类型导出）
    api.js          # API 封装（支持可选 localStorage up366_api_key -> X-API-Key）
    collector.js    # 一键书签 / Console 同步脚本生成器
    components/     # ImportModal（同步代码 / JSON / HTML 导入）
deploy/
  up366-service.service
  nginx-up366.revlm.com.conf
.github/workflows/
  release.yml       # 代码生成、构建、冒烟测试、打包与二进制发布
```

## API 概览
- `GET  /api/health` — 运行状态、连接池与 writeback 指标
- `GET  /api/overview` — 仪表盘聚合数据（统计、题型分布、同步历史、产出文件列表）
- `GET  /api/reports?q=&limit=&offset=` — 报告列表
- `POST /api/reports` — 入库/更新结构化报告 JSON（按 `sourceKey` 去重）
- `POST /api/reports/import-html` — 导入报告页 HTML，由后端解析入库
- `GET  /api/reports/:id` — 获取完整报告详情
- `PATCH /api/reports/:id` — 更新标题、标签、备注
- `DELETE /api/reports/:id` — 删除报告
- `GET  /api/reports/:id/export?format=md|html|json|tsv&scope=all|wrong&answers=1|0&my=1|0&meta=1|0` — 单报告导出
- `GET  /api/questions?kind=&wrong=&q=&limit=` — 格式化题目筛选
- `GET  /api/questions/wrong?q=` — 跨报告错题汇总
- `GET  /api/sync/keys` — 已同步 `sourceKey` 列表
- `POST /api/sync/progress` — 上报/更新同步进度
- `GET  /api/exports` — 自动产出文件列表（`formatted_all.*`、`wrong-book.*`、`kind_<type>.*`）
- `GET  /api/exports/formatted?format=json|md|html|tsv&kind=&wrong=0|1` — 按题型导出
- `GET  /api/exports/wrong-book?format=md|html|tsv` — 下载错题总集
- `GET  /api/exports/file/:name` — 下载自动产出文件（带路径穿越校验）
- `POST /api/admin/flush` — 刷新 `pg::writeback` 缓存
- `POST /api/admin/reformat` — 重新格式化全部题目并重建导出文件

## CI/CD 与部署
推送 `main` 或标签 `v*` 会触发 [`.github/workflows/release.yml`](./.github/workflows/release.yml)：
1. 启动 PostgreSQL 18 服务，合并迁移后执行 `pg_tablegen` 与零手写 SQL 护栏检查，编译 C++20 服务端；
2. 运行冒烟测试（健康检查、非法 ID `400`、路径穿越 `404`、入库、`overview`、`sync/progress`、`reformat`、`exports`、`writeback` flush、`PATCH`、`DELETE`）；
3. 构建 React + Vite 前端；
4. 仅打包二进制与部署配置（`bin/up366-server`、`dist/`、`deploy/`）生成 `up366-linux-x86_64.tar.gz` 与 SHA-256（不含源码）；
5. 通过 SSH 上传至远端 `mktemp -d` 临时目录，校验 SHA-256，保留 `up366-server.prev` 与 `dist.prev`，原子替换并重启服务；若健康检查失败自动回滚。

GitHub Secrets：`DEPLOY_HOST`、`DEPLOY_USER`、`DEPLOY_SSH_KEY`，以及可选的 `DEPLOY_KNOWN_HOSTS`（未配置时回退至 `ssh-keyscan`）。

## 鉴权
生产站点 `up366.revlm.com` 由 Cloudflare Access 保护。若在 Access 之外直接调用 API，可在服务端 `/opt/up366/env` 中设置：
```ini
UP366_API_KEY=你的密钥
```
重启 `up366-service` 后，接口将校验 `X-API-Key` 或 `Authorization: Bearer <key>`（前端可按需在 `localStorage` 中设置 `up366_api_key`）。
