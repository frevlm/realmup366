# UP366 作业中心（C++20 + `frevlm/libpg` + React）

开源仓库 `frevlm/realmup366` 提供天学网（UP366）作业浏览、按需拉取与多格式导出。线上实例 `up366.revlm.com` 经 Cloudflare Proxy 提供服务，应用自身负责用户认证。

- **访问地址**：`https://up366.revlm.com/`
- **后端**：C++20（`frevlm/libpg` v0.4.0 + `cpp-httplib` + `nlohmann/json` + PostgreSQL 18），`systemd` 守护进程 `up366-service`
- **前端**：React + Vite 构建的静态 SPA，由 Nginx 提供并反代 `/api/` 至 `127.0.0.1:18366`
- **按需拉取**：后端通过 libcurl 查询已完成作业和拉取所选作业详情，部署流程关闭旧的小时级采集定时器

## `frevlm/libpg` 特性
- **`pg::migrate`**：启动时自动执行数据库迁移，通过 advisory lock 与 SHA-256 校验记账于 `libpg.migrations`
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
    liquid-glass/   # 液体玻璃设计系统的 tokens、样式与 WebGL 渲染器，原样引入
    water.js        # 挂载水面，让水流向当前焦点
deploy/
  up366-service.service
  up366-collector.service
  up366-collector.timer
  nginx-up366.revlm.com.conf
.github/workflows/
  release.yml       # 代码生成、构建、冒烟测试、打包与二进制发布
```

## 登录与绑定

本站账号可独立注册和登录。需要拉取天学网作业时，从作业中心选择「绑定天学网账号」，用天学网学生账号、密码和官方滑块验证绑定，也可以使用已有的请求 Cookie。一个本站账号可以绑定多个天学网账号，每个天学网 UID 同一时间只归属一个本站账号，会话过期后可单独更新。

此次升级会从已有绑定补录天学网 UID，保留已有绑定和本站登录会话。从仅支持单一绑定的旧版本升级时，迁移会撤销当时已绑定账号的旧会话，相关用户需要重新登录本站。曾在预览中仅使用天学网登录的用户，需要注册本站账号后重新绑定。

## 管理员

升级后，已有本站账号默认是普通用户。先注册并确认管理员账号可以正常登录，再在服务器上通过 `UP366_PG_DSN` 指向本站数据库，运行 `up366-server --grant-admin 用户名`。使用仓库的 systemd 部署时可以运行以下命令，将 `site_admin` 换成自己的本站用户名。

```bash
sudo systemd-run --wait --pipe --collect --uid=ubuntu \
  --property=EnvironmentFile=/opt/up366/env \
  /opt/up366/bin/up366-server --grant-admin site_admin
```

重新登录后，从账号菜单进入「用户管理」。可以按用户名搜索和分页查看账号、查看绑定数量、授予或撤销管理员权限、停用或启用普通用户，以及撤销其他账号的所有登录会话。更改角色或停用账号会撤销该账号已有会话，启用后用户需重新登录。管理员不能通过管理后台操作自己的账号。停用其他管理员前需先撤销其管理员权限。

## API 概览
- `POST /api/account/register, POST /api/account/login` — 用 username 和 password 注册或登录
- `POST /api/account/up366/bind` — 登录本站后，用天学网账号、密码和滑块验证 token 添加绑定。有 `up366Uid` 查询参数时只更新对应绑定。
- `GET  /api/account` — 返回当前账号的 `id`、`username`、`isAdmin` 和 `up366Uids`
- `POST /api/account/up366` — 登录本站后，用天学网 Cookie 添加绑定或按 `up366Uid` 更新会话
- `POST /api/account/logout` — 注销本站会话
- `GET  /api/health` — 运行状态，认证后返回连接池与 writeback 指标
- `GET  /api/overview` — 仪表盘聚合数据（统计、题型分布、同步历史、产出文件列表）
- `GET  /api/reports?q=&limit=&offset=` — 已保存作业列表
- `GET  /api/up366/courses?up366Uid=` — 指定天学网账号的课程列表
- `GET  /api/up366/assignments?up366Uid=&courseId=&limit=&offset=` — 选中课程的已完成作业摘要
- `POST /api/up366/assignments/import?up366Uid=&courseId=&studyTaskId=` — 按账号拉取作业或复用该账号的缓存，返回报告 ID
- `POST /api/reports` — 入库/更新结构化报告 JSON（按 `sourceKey` 去重）
- `POST /api/reports/import-html` — 导入报告页 HTML，由后端解析入库
- `GET  /api/reports/:id` — 获取完整报告详情
- `PATCH /api/reports/:id` — 更新标题、标签、备注
- `DELETE /api/reports/:id` — 删除报告
- `GET  /api/reports/:id/export?format=&scope=all|wrong` — 单报告导出，见[导出格式](#导出格式)
- `GET  /api/questions?kind=&wrong=&q=&limit=&offset=` — 格式化题目筛选
- `GET  /api/questions/wrong?kind=&q=&limit=&offset=` — 跨报告错题查询
- `GET  /api/sync/keys` — 已同步 `sourceKey` 列表
- `POST /api/sync/progress` — 上报/更新同步进度
- `GET  /api/exports` — 自动产出文件列表（`formatted_all.*`、`wrong-book.*`、`kind_<type>.*`，四种格式都有）
- `GET  /api/exports/formatted?format=&kind=&wrong=0|1&q=` — 导出所有符合筛选条件的题目，不写 `format` 时为 `json`
- `GET  /api/exports/wrong-book?format=` — 下载错题总集
- `GET  /api/exports/file/:name` — 下载自动产出文件（带路径穿越校验）
- `GET  /api/admin/users?q=&offset=` — 管理员按用户名查找本站账号，每页 20 个
- `POST /api/admin/users/:id/action` — 管理员提交 JSON 字段 `action`，支持 `grant-admin`、`revoke-admin`、`disable`、`enable`、`revoke-sessions`
- `POST /api/admin/flush` — 刷新 `pg::writeback` 缓存
- `POST /api/admin/reformat` — 重新格式化全部题目并重建导出文件

### 导出格式

所有导出和自动产出文件共用四种 `format`，内容和顺序一致：题号、题型、错题标记、得分，听力原文、题干、选项，我的作答、答案、解析。

| `format` | 用途 |
| --- | --- |
| `md` | Markdown 文档，默认 |
| `html` | 网页，可打印或另存为 PDF |
| `tsv` | Anki 卡片，三列依次为正面、背面、标签（`up366 题型 标题 wrong`） |
| `json` | 数据，`{title, onlyWrong, sections: [{title, questions}]}`，可以直接交给 `POST /api/reports` 重新导入 |

`answers=0` 去掉答案和解析，`my=0` 去掉我的作答，`meta=0` 去掉错题标记和得分。文件名是标题加上题型、「（仅错题）」或「（空白卷）」。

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
2. 在绑定表单输入天学网学生账号或手机号和密码，完成滑块验证。绑定表单也可以接收 [天学网学生端](https://student.up366.cn/) `currentuser` 请求的 Cookie。
3. 绑定多个学生账号后，在作业中心选择要查看的账号。会话过期时，更新对应账号的天学网会话。

首页显示所选学生账号的课程和已完成作业，每页 20 份。点击「查看作业」才会读取试卷详情，可查看错题并导出当前作业。缓存按本站账号和天学网 UID 隔离，有效期为 7 天。

## 鉴权与上线

本站会话使用 `Secure`、`HttpOnly` Cookie，7 天后过期。登录、绑定、注销、按需导入及用户管理的 POST 接口需要请求头 `X-UP366-Request: 1`。用户管理接口需要管理员的本站会话。天学网密码只用于本次登录请求，天学网签发的 Cookie 加密保存在数据库中。

旧版手动导入、维护和批量导出接口使用 `X-API-Key` 或 `Authorization: Bearer <key>`。旧报告由这些接口管理。本站登录用户可查看和导出自己按需拉取的单份报告。`/api/health` 可匿名探活，详细统计需要管理密钥。

服务端需要 PostgreSQL、libcurl、libsodium 和 OpenSSL。Ubuntu 24.04 的运行包为 `libcurl4t64`、`libsodium23` 和 `libssl3t64`。部署时继续从 `/opt/up366/env` 读取 `UP366_PG_DSN` 和 `UP366_API_KEY`。GitHub Actions 首次部署会生成 `/opt/up366/account.env`，并以 `0600` 权限保存 32 字节加密密钥。手动部署时使用 `openssl rand -hex 32` 生成 `UP366_COOKIE_KEY` 并保存到该文件。升级和恢复数据库时使用同一把密钥。

部署新版本后，先验证本站的注册、登录、绑定和报告隔离，再移除 `up366.revlm.com` 对应的 Cloudflare Access 应用。Cloudflare DNS 代理和 HTTPS 继续提供服务。旧采集定时器由部署流程关闭，按需拉取使用各用户绑定的会话。
