import React, { useCallback, useEffect, useRef, useState } from 'react';
import { api } from './api.js';
import { AccountForm, BindForm, Up366Form } from './components/AccountForms.jsx';

const PAGE_SIZE = 20;

function useRequest(load) {
  const [result, setResult] = useState(null);
  useEffect(() => {
    if (!load) return;
    const controller = new AbortController();
    load(controller.signal).then(
      (data) => { if (!controller.signal.aborted) setResult({ load, data }); },
      (error) => { if (!controller.signal.aborted) setResult({ load, error: error.message, status: error.status }); },
    );
    return () => controller.abort();
  }, [load]);
  return result?.load === load ? result : null;
}

function Failure({ message, onRetry }) {
  return (
    <div className="list-message">
      <p role="alert">{message}</p>
      <button className="btn" onClick={onRetry}>重试</button>
    </div>
  );
}

function AssignmentPage({ result, offset, setOffset, retry, empty, busy, renderItem }) {
  if (!result) return <p className="list-message" role="status">正在加载作业…</p>;
  if (result.error) return <Failure message={result.error} onRetry={retry} />;

  const { items, total } = result.data;
  return (
    <>
      {items.length ? <ul className="assignment-list">{items.map(renderItem)}</ul> : (
        <p className="list-message">{total && offset ? '这一页没有作业' : empty}</p>
      )}
      {(total > 0 || offset > 0) && (
        <footer className="assignment-pagination">
          <span>共 {total} 份作业 · 第 {Math.floor(offset / PAGE_SIZE) + 1} 页</span>
          <div className="button-row">
            <button className="btn" disabled={busy || offset === 0}
              onClick={() => setOffset(Math.max(0, offset - PAGE_SIZE))}>上一页</button>
            <button className="btn" disabled={busy || offset + PAGE_SIZE >= total}
              onClick={() => setOffset(offset + PAGE_SIZE)}>下一页</button>
          </div>
        </footer>
      )}
    </>
  );
}

function dateLabel(value) {
  if (!value) return '';
  const date = new Date(value);
  return Number.isNaN(date.getTime()) ? '' : date.toLocaleDateString('zh-CN');
}

function scoreLabel({ score, fullScore }) {
  if (score == null) return '';
  return fullScore == null ? `${score} 分` : `${score} / ${fullScore} 分`;
}

function UpstreamAssignments({ uid, onOpen }) {
  const [courseId, setCourseId] = useState('');
  const [offset, setOffset] = useState(0);
  const [courseAttempt, setCourseAttempt] = useState(0);
  const [pageAttempt, setPageAttempt] = useState(0);
  const [pending, setPending] = useState(null);
  const [failure, setFailure] = useState(null);
  const openRequest = useRef(null);
  useEffect(() => () => openRequest.current?.abort(), []);
  const retryCourses = () => setCourseAttempt((value) => value + 1);
  const retryPage = () => setPageAttempt((value) => value + 1);
  const loadCourses = useCallback((signal) => api.listCourses(uid, signal), [uid, courseAttempt]);
  const courses = useRequest(loadCourses);
  const choices = courses?.data?.items ?? [];
  const selectedCourse = courseId || choices[0]?.id;
  const loadPage = useCallback(
    (signal) => api.listAssignments({ up366Uid: uid, courseId: selectedCourse, limit: PAGE_SIZE, offset }, signal),
    [uid, selectedCourse, offset, pageAttempt],
  );
  const page = useRequest(selectedCourse ? loadPage : null);

  async function open(taskId) {
    const controller = new AbortController();
    openRequest.current = controller;
    setPending(taskId);
    setFailure(null);
    try {
      const { id } = await api.openAssignment(uid, selectedCourse, taskId, controller.signal);
      if (!controller.signal.aborted) onOpen(id);
    } catch (error) {
      if (!controller.signal.aborted) setFailure({ taskId, message: error.message });
    } finally {
      if (!controller.signal.aborted) {
        openRequest.current = null;
        setPending(null);
      }
    }
  }

  return (
    <section className="card assignment-panel" aria-label="天学网作业">
      {!courses && <p className="list-message" role="status">正在加载课程…</p>}
      {courses?.error && <Failure message={courses.error}
        onRetry={retryCourses} />}
      {courses?.data && choices.length === 0 && <p className="list-message">天学网暂无可用课程</p>}
      {choices.length > 0 && (
        <>
          <div className="assignment-toolbar">
            <label htmlFor="assignment-course">课程</label>
            <select id="assignment-course" className="field-input" value={selectedCourse} disabled={pending !== null}
              onChange={(event) => { setCourseId(event.target.value); setOffset(0); setFailure(null); }}>
              {choices.map((course) => <option key={course.id} value={course.id}>{course.name}</option>)}
            </select>
            <button className="btn" disabled={pending !== null} onClick={retryPage}>刷新</button>
          </div>
          <AssignmentPage result={page} offset={offset} setOffset={setOffset} retry={retryPage}
            empty="这门课程暂无已完成作业" busy={pending !== null} renderItem={(task) => {
              const timestamp = task.studyDate > 0 && task.studyDate < 1e12 ? task.studyDate * 1000 : task.studyDate;
              const date = dateLabel(timestamp);
              return (
                <li className="assignment-row" key={task.id}>
                  <div>
                    <strong>{task.title}</strong>
                    {date && <div className="assignment-meta">{date}</div>}
                    {failure?.taskId === task.id && <div className="assignment-error" role="alert">{failure.message}</div>}
                  </div>
                  <button className="btn btn-primary" disabled={pending !== null} onClick={() => open(task.id)}>
                    {pending === task.id ? '正在打开…' : '查看作业'}
                  </button>
                </li>
              );
            }}
          />
        </>
      )}
    </section>
  );
}

function mediaUrl(value) {
  if (typeof value !== 'string' || !value) return null;
  try {
    const url = new URL(value, window.location.href);
    return ['https:', 'http:'].includes(url.protocol) ? url.href : null;
  } catch {
    return null;
  }
}

function QuestionMedia({ media }) {
  const images = Array.isArray(media?.images) ? media.images : [];
  const audio = Array.isArray(media?.audio) ? media.audio : [];
  return (
    <>
      {images.map((item, index) => {
        const src = mediaUrl(item?.url);
        return src && <img className="question-image" key={index} src={src} alt={item.alt || '题图'} loading="lazy" />;
      })}
      {audio.map((item, index) => {
        const src = mediaUrl(item?.url);
        return src && <audio className="question-audio" key={index} src={src} controls preload="none"
          aria-label={item.title || '听力音频'} />;
      })}
    </>
  );
}

function AssignmentDetail({ id, onBack }) {
  const [attempt, setAttempt] = useState(0);
  const [onlyWrong, setOnlyWrong] = useState(false);
  const [downloadError, setDownloadError] = useState('');
  const load = useCallback((signal) => api.getReport(id, signal), [id, attempt]);
  const result = useRequest(load);
  const report = result?.data;
  const sections = report?.sections.map((section) => ({
    ...section, questions: onlyWrong ? section.questions.filter((question) => question.isWrong) : section.questions,
  })).filter((section) => section.questions.length) ?? [];

  async function handleDownload(event) {
    event.preventDefault();
    setDownloadError('');
    try {
      await api.download(event.currentTarget.href);
    } catch (error) {
      setDownloadError(error.message);
    }
  }

  return (
    <>
      <button className="btn back-button" onClick={onBack}>← 返回作业列表</button>
      {!result && <p className="card" role="status">正在读取作业…</p>}
      {result?.error && <section className="card"><Failure message={result.error}
        onRetry={() => setAttempt((value) => value + 1)} /></section>}
      {report && (
        <>
          <header className="card assignment-header">
            <div>
              <h1>{report.title}</h1>
              <p>{[`${report.questionCount} 题`, `${report.wrongCount} 道错题`, scoreLabel(report), report.tags].filter(Boolean).join(' · ')}</p>
            </div>
            <div className="button-row" aria-label="导出当前作业">
              {['md', 'html', 'json', 'tsv'].map((format) => (
                <a className="btn" key={format} href={api.reportExportUrl(id, format, onlyWrong)} onClick={handleDownload}>
                  导出 {format.toUpperCase()}
                </a>
              ))}
            </div>
            {downloadError && <div className="assignment-error" role="alert">{downloadError}</div>}
          </header>
          <div className="seg detail-filter" aria-label="筛选作业题目">
            <button className={onlyWrong ? '' : 'active'} aria-pressed={!onlyWrong} onClick={() => setOnlyWrong(false)}>全部题目</button>
            <button className={onlyWrong ? 'active' : ''} aria-pressed={onlyWrong} onClick={() => setOnlyWrong(true)}>仅错题</button>
          </div>
          {!sections.length && <p className="card list-message">{onlyWrong ? '这份作业没有错题' : '这份作业暂无题目'}</p>}
          {sections.map((section, index) => (
            <section className="card question-section" key={index}>
              <h2>{section.title || '题目'}</h2>
              {section.questions.map((question) => (
                <article className="question-item" key={question.id}>
                  <h3>
                    {[question.number, question.kindLabel || question.type, scoreLabel(question)].filter(Boolean).join(' · ')}
                    {question.isWrong && <span className="q-badge wrong">错题</span>}
                  </h3>
                  {question.stem && <p className="question-text">{question.stem}</p>}
                  <QuestionMedia media={question.media} />
                  {question.options.length > 0 && (
                    <ul className="question-options">{question.options.map((option, optionIndex) => (
                      <li key={optionIndex}>
                        {typeof option === 'string' ? option : [option?.label, option?.content].filter(Boolean).join(' ')}
                      </li>
                    ))}</ul>
                  )}
                  {(question.answer || question.analysis || question.transcript) && (
                    <details>
                      <summary>查看答案与解析</summary>
                      {question.answer && <p className="question-text"><strong>答案</strong>{'\n'}{question.answer}</p>}
                      {question.analysis && <p className="question-text"><strong>解析</strong>{'\n'}{question.analysis}</p>}
                      {question.transcript && <p className="question-text"><strong>听力原文</strong>{'\n'}{question.transcript}</p>}
                    </details>
                  )}
                </article>
              ))}
            </section>
          ))}
        </>
      )}
    </>
  );
}

function UserAdmin({ currentId }) {
  const [search, setSearch] = useState('');
  const [query, setQuery] = useState('');
  const [offset, setOffset] = useState(0);
  const [revision, setRevision] = useState(0);
  const [pending, setPending] = useState(false);
  const [message, setMessage] = useState(null);
  const load = useCallback((signal) => api.listUsers(query, offset, signal), [query, offset, revision]);
  const result = useRequest(load);

  function submit(event) {
    event.preventDefault();
    setQuery(search.trim());
    setOffset(0);
    setMessage(null);
    setRevision((value) => value + 1);
  }

  async function act(user, action, label, note) {
    if (!window.confirm(`确定对「${user.username}」执行“${label}”？${note || ''}`)) return;
    setPending(true);
    setMessage(null);
    try {
      await api.manageUser(user.id, action);
      setMessage({ text: `${user.username}：${label}成功` });
      setRevision((value) => value + 1);
    } catch (error) {
      setMessage({ text: error.message, error: true });
    } finally {
      setPending(false);
    }
  }

  const page = result?.data;
  return (
    <section className="card user-admin" aria-labelledby="user-admin-title">
      <h2 id="user-admin-title">用户管理</h2>
      <form className="assignment-toolbar" onSubmit={submit} role="search">
        <label htmlFor="user-search">用户名</label>
        <input id="user-search" className="field-input" type="search" maxLength={32}
          value={search} onChange={(event) => setSearch(event.target.value)} disabled={pending} />
        <button className="btn btn-primary" disabled={pending}>搜索</button>
      </form>
      {message && <p className={message.error ? 'assignment-error' : 'assignment-meta'}
        role={message.error ? 'alert' : 'status'}>{message.text}</p>}
      {!result && <p className="list-message" role="status">正在加载用户…</p>}
      {result?.error && <Failure message={result.error} onRetry={() => setRevision((value) => value + 1)} />}
      {page && (
        <>
          {page.items.length === 0 && <p className="list-message">当前页没有匹配的用户</p>}
          {page.items.length > 0 && (
            <ul className="assignment-list">
              {page.items.map((user) => (
                <li className="assignment-row" key={user.id}>
                  <div>
                    <strong>{user.username}</strong>{user.id === currentId && <span>（当前账号）</span>}
                    <div className="assignment-meta">
                      {user.isAdmin ? '管理员' : '普通用户'} · {user.disabled ? '已停用' : '已启用'}
                      {' · '}{user.bindingCount} 个天学网绑定
                    </div>
                  </div>
                  {user.id !== currentId && (
                    <div className="button-row">
                      {!user.disabled && (
                        <button className="btn btn-sm" disabled={pending}
                          onClick={() => act(user, user.isAdmin ? 'revoke-admin' : 'grant-admin',
                            user.isAdmin ? '撤销管理员' : '设为管理员', '该账号需要重新登录。')}>
                          {user.isAdmin ? '撤销管理员' : '设为管理员'}
                        </button>
                      )}
                      {!user.isAdmin && (
                        <button className={`btn btn-sm${user.disabled ? '' : ' btn-danger'}`} disabled={pending}
                          onClick={() => act(user, user.disabled ? 'enable' : 'disable',
                            user.disabled ? '启用账号' : '停用账号', user.disabled ? '' : '该账号的现有会话将失效。')}>
                          {user.disabled ? '启用账号' : '停用账号'}
                        </button>
                      )}
                      {!user.disabled && (
                        <button className="btn btn-sm" disabled={pending}
                          onClick={() => act(user, 'revoke-sessions', '撤销所有会话', '该账号需要重新登录。')}>
                          撤销所有会话
                        </button>
                      )}
                    </div>
                  )}
                </li>
              ))}
            </ul>
          )}
          {(offset > 0 || page.hasMore) && (
            <footer className="assignment-pagination">
              <span>第 {Math.floor(offset / page.limit) + 1} 页</span>
              <div className="button-row">
                <button className="btn" disabled={pending || offset === 0}
                  onClick={() => setOffset(Math.max(0, offset - page.limit))}>上一页</button>
                <button className="btn" disabled={pending || !page.hasMore}
                  onClick={() => setOffset(offset + page.limit)}>下一页</button>
              </div>
            </footer>
          )}
        </>
      )}
    </section>
  );
}

function AssignmentsWorkspace({ account, onAccount }) {
  const [selectedUid, setSelectedUid] = useState(null);
  const [reportId, setReportId] = useState(null);
  const [binding, setBinding] = useState(null);
  const [manualBinding, setManualBinding] = useState(false);
  const uid = selectedUid ?? account.up366Uids[0];

  function openReport(id) {
    setReportId(id);
    window.scrollTo(0, 0);
  }

  function closeBinding() {
    setManualBinding(false);
    setBinding(null);
  }

  function finishBinding(profile) {
    setSelectedUid(profile.boundUp366Uid);
    setReportId(null);
    onAccount(profile);
    closeBinding();
  }

  if (binding) {
    return manualBinding
      ? <BindForm uid={binding.uid} onCancel={closeBinding} onBound={finishBinding}
          onAlternative={() => setManualBinding(false)} />
      : <Up366Form uid={binding.uid} onSuccess={finishBinding} onCancel={closeBinding}
          onAlternative={() => setManualBinding(true)} />;
  }

  if (!uid) {
    return (
      <section className="card account-card" aria-labelledby="up366-unbound-title">
        <h2 id="up366-unbound-title">尚未绑定天学网账号</h2>
        <p>绑定是可选的。需要查看天学网作业时，可以随时添加账号。</p>
        <button className="btn btn-primary" onClick={() => setBinding({})}>绑定天学网账号</button>
      </section>
    );
  }

  return (
    <>
      <div className="assignment-toolbar">
        <label htmlFor="active-up366-account">天学网账号</label>
        <select id="active-up366-account" className="field-input" value={uid} onChange={(event) => {
          setSelectedUid(event.target.value);
          setReportId(null);
        }}>
          {account.up366Uids.map((value) => <option key={value} value={value}>UID {value}</option>)}
        </select>
        <button className="btn" onClick={() => setBinding({ uid })}>更新会话</button>
        <button className="btn" onClick={() => setBinding({})}>绑定其他账号</button>
      </div>
      <div hidden={reportId !== null}><UpstreamAssignments key={uid} uid={uid} onOpen={openReport} /></div>
      {reportId !== null && <AssignmentDetail key={reportId} id={reportId} onBack={() => setReportId(null)} />}
    </>
  );
}

function Workspace({ account, onAccount, onLogout }) {
  const [admin, setAdmin] = useState(false);
  const [loggingOut, setLoggingOut] = useState(false);
  const [error, setError] = useState('');
  const showAdmin = account.isAdmin && admin;

  async function logout() {
    setLoggingOut(true);
    setError('');
    try {
      await api.logout();
      onLogout();
    } catch (failure) {
      setError(failure.message);
      setLoggingOut(false);
    }
  }

  return (
    <>
      <header className="assignment-header">
        <div>
          <h1>{showAdmin ? '管理后台' : '作业中心'}</h1>
          <p>{account.username}</p>
        </div>
        <div className="button-row">
          {account.isAdmin && (
            <button className="btn" disabled={loggingOut} onClick={() => setAdmin(!showAdmin)}>
              {showAdmin ? '返回作业中心' : '管理后台'}
            </button>
          )}
          <button className="btn" disabled={loggingOut} onClick={logout}>退出登录</button>
        </div>
      </header>
      {error && <p className="assignment-error" role="alert">{error}</p>}
      {showAdmin
        ? <UserAdmin currentId={account.id} />
        : <AssignmentsWorkspace account={account} onAccount={onAccount} />}
    </>
  );
}

export default function App() {
  const [account, setAccount] = useState(undefined);
  const [attempt, setAttempt] = useState(0);
  const load = useCallback((signal) => api.currentAccount(signal), [attempt]);
  const session = useRequest(account === undefined ? load : null);

  useEffect(() => {
    if (session?.data) setAccount(session.data);
    if (session?.status === 401) setAccount(null);
  }, [session]);

  useEffect(() => {
    const expire = () => setAccount(null);
    window.addEventListener('up366:session-expired', expire);
    return () => window.removeEventListener('up366:session-expired', expire);
  }, []);

  return (
    <main className="assignment-app">
      {account === undefined && (
        session?.error && session.status !== 401
          ? <Failure message={session.error} onRetry={() => setAttempt((value) => value + 1)} />
          : <p role="status">正在检查登录状态…</p>
      )}
      {account === null && <AccountForm onLogin={setAccount} />}
      {account && <Workspace account={account}
        onAccount={(profile) => setAccount((current) => current === account ? profile : current)}
        onLogout={() => setAccount(null)} />}
    </main>
  );
}
