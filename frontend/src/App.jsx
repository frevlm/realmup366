import React, { useCallback, useEffect, useRef, useState } from 'react';
import { api } from './api.js';
import { AccountForm, BindForm, Up366Form } from './components/AccountForms.jsx';
import { Icon, IconButton, Menu } from './components/Controls.jsx';
import { Picker } from './components/Picker.jsx';
import { flowTo, mountWater } from './water.js';

const PAGE_SIZE = 20;
const FORMATS = { html: '打印 / PDF', md: 'Markdown 文档', tsv: 'Anki 卡片', json: 'JSON 数据' };
const HOME = 'home';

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

function Page({ title, meta, tools, hidden, children }) {
  return (
    <section className="page" hidden={hidden}>
      {tools && <div className="tools">{tools}</div>}
      <div className="scroll">
        <h1>{title}</h1>
        {meta && <div className="page-meta">{meta}</div>}
        {children}
      </div>
    </section>
  );
}

function Pager({ offset, size, more, disabled, onChange }) {
  if (!offset && !more) return null;
  return (
    <div className="pager">
      <IconButton icon="previous" label="上一页" disabled={disabled || offset === 0}
        onClick={() => onChange(Math.max(0, offset - size))} />
      <span>第 {Math.floor(offset / size) + 1} 页</span>
      <IconButton icon="next" label="下一页" disabled={disabled || !more} onClick={() => onChange(offset + size)} />
    </div>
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

function CourseAssignments({ uid, course, onOpen, hidden }) {
  const [offset, setOffset] = useState(0);
  const [pageAttempt, setPageAttempt] = useState(0);
  const [pending, setPending] = useState(null);
  const [failure, setFailure] = useState(null);
  const openRequest = useRef(null);
  useEffect(() => () => openRequest.current?.abort(), []);
  const retryPage = () => setPageAttempt((value) => value + 1);
  const loadPage = useCallback(
    (signal) => api.listAssignments({ up366Uid: uid, courseId: course.id, limit: PAGE_SIZE, offset }, signal),
    [uid, course.id, offset, pageAttempt],
  );
  const page = useRequest(loadPage);
  const { items = [], total } = page?.data ?? {};

  async function open(taskId) {
    const controller = new AbortController();
    openRequest.current = controller;
    setPending(taskId);
    setFailure(null);
    try {
      const { id } = await api.openAssignment(uid, course.id, taskId, controller.signal);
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
    <Page title={course.name} hidden={hidden} meta={(
      <>
        {page?.data && `${total} 份作业`}
        <IconButton icon="refresh" label="刷新" disabled={pending !== null} onClick={retryPage} />
      </>
    )}>
      {!page && <p className="list-message" role="status">正在加载作业…</p>}
      {page?.error && <Failure message={page.error} onRetry={retryPage} />}
      {page?.data && !items.length && (
        <p className="list-message">{total && offset ? '这一页没有作业' : '这门课程暂无已完成作业'}</p>
      )}
      {items.length > 0 && (
        <ul className="sheet rows">
          {items.map((task) => {
            const timestamp = task.studyDate > 0 && task.studyDate < 1e12 ? task.studyDate * 1000 : task.studyDate;
            return (
              <li key={task.id}>
                <button className="assignment-row" disabled={pending !== null} aria-busy={pending === task.id}
                  onClick={() => open(task.id)}>
                  <strong>{task.title}</strong>
                  <span>{pending === task.id ? '正在打开…' : dateLabel(timestamp)}</span>
                </button>
                {failure?.taskId === task.id && <p className="assignment-error" role="alert">{failure.message}</p>}
              </li>
            );
          })}
        </ul>
      )}
      {page?.data && <Pager offset={offset} size={PAGE_SIZE} more={offset + PAGE_SIZE < total}
        disabled={pending !== null} onChange={setOffset} />}
    </Page>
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
  const { images = [], audio = [] } = media ?? {};
  return (
    <>
      {images.map((item, index) => {
        const src = mediaUrl(item.url);
        return src && <img className="question-image" key={index} src={src} alt={item.alt || '题图'} loading="lazy" />;
      })}
      {audio.map((item, index) => {
        const src = mediaUrl(item.url);
        return src && <audio className="question-audio" key={index} src={src} controls preload="none"
          aria-label={item.title || '听力音频'} />;
      })}
    </>
  );
}

const kind = (question) => question?.kindLabel || question?.type;

function AssignmentDetail({ id, onBack }) {
  const [attempt, setAttempt] = useState(0);
  const [onlyWrong, setOnlyWrong] = useState(false);
  const [exporting, setExporting] = useState(false);
  const [downloadError, setDownloadError] = useState('');
  const load = useCallback((signal) => api.getReport(id, signal), [id, attempt]);
  const result = useRequest(load);
  const report = result?.data;
  const all = report?.sections ?? [];
  const sections = all.map((section) => (
    { ...section, questions: section.questions.filter((question) => !onlyWrong || question.isWrong) }
  )).filter((section) => section.questions.length);
  const count = (wrong) => all.flatMap((section) => section.questions).filter((q) => !wrong || q.isWrong).length;

  async function handleDownload(event) {
    event.preventDefault();
    if (exporting) return;
    setDownloadError('');
    setExporting(true);
    try {
      await api.download(event.currentTarget.href);
    } catch (error) {
      setDownloadError(error.message);
    } finally {
      setExporting(false);
    }
  }

  return (
    <Page title={report?.title ?? '作业详情'}
      meta={report && [scoreLabel(report), report.tags].filter(Boolean).join(' · ')}
      tools={(
        <>
          <div className="lg-glass pill"><IconButton icon="back" label="返回作业列表" onClick={onBack} /></div>
          {report && (
            <div className="lg-glass pill">
              <Picker label="筛选作业题目" value={onlyWrong} onChange={setOnlyWrong}
                items={[{ id: false, name: `全部 ${count(false)}` }, { id: true, name: `错题 ${count(true)}` }]} />
              <Menu label={exporting ? '正在导出…' : '导出'} busy={exporting}>
                {Object.entries(FORMATS).map(([format, name]) => (
                  <a className="ghost" key={format} href={api.reportExportUrl(id, format, onlyWrong)}
                    aria-disabled={exporting} onClick={handleDownload}>{name}</a>
                ))}
              </Menu>
            </div>
          )}
          {downloadError && <p className="assignment-error" role="alert">{downloadError}</p>}
        </>
      )}>
      {!result && <p className="list-message" role="status">正在读取作业…</p>}
      {result?.error && <Failure message={result.error} onRetry={() => setAttempt((value) => value + 1)} />}
      {report && !sections.length && <p className="list-message">{onlyWrong ? '这份作业没有错题' : '这份作业暂无题目'}</p>}
      {sections.length > 0 && (
        <div className="sheet">
          {sections.map((section, index) => (
            <section className="question-section" key={index}>
              <h2>{section.title || '题目'}</h2>
              {section.questions.map((question, position) => (
                <article className="question-item" key={position}>
                  <h3>
                    {[question.number, kind(question) !== kind(section.questions[position - 1]) && kind(question)].filter(Boolean).join(' · ')}
                    {(question.isWrong || (question.score != null && question.fullScore != null && question.score !== question.fullScore)) && (
                      <span className={question.isWrong ? 'q-badge' : undefined}>
                        {[question.isWrong && '错题', scoreLabel(question)].filter(Boolean).join(' ')}
                      </span>
                    )}
                  </h3>
                  {question.stem && <p className="question-text">{question.stem}</p>}
                  <QuestionMedia media={question.media} />
                  {question.options.length > 0 && (
                    <ul className="question-options">{question.options.map((option, optionIndex) => (
                      <li key={optionIndex}><b>{option.label}</b>{option.content}</li>
                    ))}</ul>
                  )}
                  {(question.answer || question.analysis || question.transcript) && (
                    <details>
                      <summary>查看答案与解析</summary>
                      <div className="answer">
                        {question.answer && <p className="question-text"><strong>答案</strong>{'\n'}{question.answer}</p>}
                        {question.analysis && <p className="question-text"><strong>解析</strong>{'\n'}{question.analysis}</p>}
                        {question.transcript && <p className="question-text"><strong>听力原文</strong>{'\n'}{question.transcript}</p>}
                      </div>
                    </details>
                  )}
                </article>
              ))}
            </section>
          ))}
        </div>
      )}
    </Page>
  );
}

// 错题订正：抽 5 道错题，自己作答后交给天学网批改。
function Corrections({ uid }) {
  const [batch, setBatch] = useState(null);
  const [answers, setAnswers] = useState({});
  const [results, setResults] = useState(null);
  const [pending, setPending] = useState(false);
  const [error, setError] = useState('');

  async function run(action) {
    setPending(true);
    setError('');
    try {
      await action();
    } catch (failure) {
      setError(failure.message);
    } finally {
      setPending(false);
    }
  }
  const draw = () => run(async () => {
    setBatch(await api.drawCorrection(uid));
    setAnswers({});
    setResults(null);
  });
  const submit = () => {
    if (!window.confirm('提交后天学网会按你的作答批改，老师能看到这次订正，提交后不能撤回。确定提交？')) return;
    run(async () => {
      const { results: marked } = await api.submitCorrection(batch.batchId, answers);
      setResults(Object.fromEntries(marked.map((item) => [item.id, item])));
    });
  };
  const set = (id, index, value) => setAnswers((current) => {
    const list = [...(current[id] ?? [])];
    list[index] = value;
    return { ...current, [id]: list };
  });
  const toggle = (question, label) => {
    const chosen = answers[question.id]?.[0] ?? '';
    set(question.id, 0, question.type === '2'
      ? (chosen.includes(label) ? chosen.replace(label, '') : chosen + label)
      : label);
  };
  const questions = batch?.questions ?? [];

  return (
    <Page title="错题订正" meta={results
      ? `订对 ${Object.values(results).filter((item) => item.right).length} / ${questions.length} 道`
      : '每次抽 5 道选择题或填空题，自己作答后提交'}
      tools={(
        <div className="lg-glass pill">
          <button className="ghost" disabled={pending} onClick={draw}>{batch ? '换一批' : '抽题'}</button>
          {questions.length > 0 && !results && (
            <button className="ghost" disabled={pending} onClick={submit}>提交订正</button>
          )}
        </div>
      )}>
      {error && <p className="assignment-error" role="alert">{error}</p>}
      {pending && <p className="list-message" role="status">请稍候…</p>}
      {batch && !questions.length && <p className="list-message">没有可订正的选择题或填空题</p>}
      {questions.length > 0 && (
        <div className="sheet">
          {questions.map((question) => {
            const result = results?.[question.id];
            const chosen = answers[question.id]?.[0] ?? '';
            return (
              <article className="question-item" key={question.id}>
                <h3>
                  {[question.number, question.name].filter(Boolean).join(' · ')}
                  {result && <span className={result.right ? undefined : 'q-badge'}>{result.right ? '订对了' : '仍有错'}</span>}
                </h3>
                {question.stem && <p className="question-text">{question.stem}</p>}
                {question.options.length > 0 && (
                  <ul className="question-options">{question.options.map((option) => (
                    <li key={option.label}><b>{option.label}</b>{option.content}</li>
                  ))}</ul>
                )}
                {question.type === '1' || question.type === '2' ? (
                  <div className="choices" role="group" aria-label="选择答案">
                    {question.options.map((option) => (
                      <button className="ghost" key={option.label} aria-pressed={chosen.includes(option.label)}
                        disabled={pending || !!results} onClick={() => toggle(question, option.label)}>{option.label}</button>
                    ))}
                  </div>
                ) : (
                  <div className="blanks">
                    {Array.from({ length: question.blanks }, (_, index) => (
                      <input className="field-input" key={index} aria-label={`第 ${index + 1} 空`}
                        placeholder={`第 ${index + 1} 空`} disabled={pending || !!results}
                        value={answers[question.id]?.[index] ?? ''}
                        onChange={(event) => set(question.id, index, event.target.value)} />
                    ))}
                  </div>
                )}
                {result && !result.right && <p className="question-text"><strong>答案</strong>{'\n'}{result.answer}</p>}
              </article>
            );
          })}
        </div>
      )}
    </Page>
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
    <Page title="用户管理" meta={(
      <form className="search" onSubmit={submit} role="search">
        <input className="field-input" type="search" maxLength={32} aria-label="用户名" placeholder="按用户名搜索"
          value={search} onChange={(event) => setSearch(event.target.value)} disabled={pending} />
        <IconButton icon="search" label="搜索" type="submit" disabled={pending} />
      </form>
    )}>
      {message && <p className={message.error ? 'assignment-error' : 'page-meta'}
        role={message.error ? 'alert' : 'status'}>{message.text}</p>}
      {!result && <p className="list-message" role="status">正在加载用户…</p>}
      {result?.error && <Failure message={result.error} onRetry={() => setRevision((value) => value + 1)} />}
      {page?.items.length === 0 && <p className="list-message">当前页没有匹配的用户</p>}
      {page?.items.length > 0 && (
        <ul className="sheet rows">
          {page.items.map((user) => (
            <li className="user-row" key={user.id}>
              <div>
                <strong>{user.username}</strong>{user.id === currentId && <span>（当前账号）</span>}
                <div className="assignment-meta">
                  {user.isAdmin ? '管理员' : '普通用户'} · {user.disabled ? '已停用' : '已启用'}
                  {' · '}{user.bindingCount} 个天学网绑定
                </div>
              </div>
              {user.id !== currentId && (
                <Menu label="操作" name={`管理 ${user.username}`}>
                  {!user.disabled && (
                    <button className="ghost" disabled={pending}
                      onClick={() => act(user, user.isAdmin ? 'revoke-admin' : 'grant-admin',
                        user.isAdmin ? '撤销管理员' : '设为管理员')}>
                      {user.isAdmin ? '撤销管理员' : '设为管理员'}
                    </button>
                  )}
                  {!user.isAdmin && (
                    <button className={`ghost${user.disabled ? '' : ' danger'}`} disabled={pending}
                      onClick={() => act(user, user.disabled ? 'enable' : 'disable',
                        user.disabled ? '启用账号' : '停用账号', user.disabled ? '' : '该账号的现有会话将失效。')}>
                      {user.disabled ? '启用账号' : '停用账号'}
                    </button>
                  )}
                  {!user.disabled && (
                    <button className="ghost" disabled={pending}
                      onClick={() => act(user, 'revoke-sessions', '撤销所有会话', '该账号需要重新登录。')}>
                      撤销所有会话
                    </button>
                  )}
                </Menu>
              )}
            </li>
          ))}
        </ul>
      )}
      {page && <Pager offset={offset} size={page.limit} more={page.hasMore} disabled={pending} onChange={setOffset} />}
    </Page>
  );
}

function Workspace({ account, onAccount, onLogout }) {
  const [selectedUid, setSelectedUid] = useState(null);
  const [courseId, setCourseId] = useState(null);
  const [courseAttempt, setCourseAttempt] = useState(0);
  const [view, setView] = useState({}); // 默认是作业列表，也可以是 { reportId }、{ binding }、{ corrections } 或 { admin }
  const [loggingOut, setLoggingOut] = useState(false);
  const [error, setError] = useState('');
  const uid = selectedUid ?? account.up366Uids[0];
  const loadCourses = useCallback((signal) => api.listCourses(uid, signal), [uid, courseAttempt]);
  const courses = useRequest(uid ? loadCourses : null);
  const choices = courses?.data?.items ?? [];
  const course = choices.find((item) => item.id === courseId) ?? choices[0];
  const admin = account.isAdmin && view.admin;
  const places = choices.length ? choices : [{ id: HOME, name: '作业中心' }];

  function selectAccount(value) {
    setSelectedUid(value);
    setCourseId(null);
    setView({});
  }

  function finishBinding(profile) {
    selectAccount(profile.boundUp366Uid);
    setCourseAttempt((value) => value + 1);
    onAccount(profile);
  }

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

  function content() {
    if (admin) return <UserAdmin currentId={account.id} />;
    if (view.corrections && uid) return <Corrections key={uid} uid={uid} />;
    if (view.binding) {
      const { uid: target, manual } = view.binding;
      const Form = manual ? BindForm : Up366Form;
      return <Form key={target} uid={target} onCancel={() => setView({})} onSuccess={finishBinding}
        onAlternative={() => setView({ binding: { uid: target, manual: !manual } })} />;
    }
    if (!uid) {
      return (
        <section className="lg-glass account-card" aria-labelledby="up366-unbound-title">
          <h2 id="up366-unbound-title">尚未绑定天学网账号</h2>
          <p>绑定是可选的。需要查看天学网作业时，可以随时添加账号。</p>
          <button className="lg-liquid btn-liquid" ref={flowTo} onClick={() => setView({ binding: {} })}>绑定天学网账号</button>
        </section>
      );
    }
    if (!course) {
      return (
        <Page title="作业中心">
          {!courses && <p className="list-message" role="status">正在加载课程…</p>}
          {courses?.error && <Failure message={courses.error} onRetry={() => setCourseAttempt((value) => value + 1)} />}
          {courses?.data && <p className="list-message">天学网暂无可用课程</p>}
        </Page>
      );
    }
    return (
      <>
        <CourseAssignments key={`${uid}-${course.id}`} uid={uid} course={course} hidden={view.reportId != null}
          onOpen={(reportId) => setView({ reportId })} />
        {view.reportId != null && <AssignmentDetail key={view.reportId} id={view.reportId} onBack={() => setView({})} />}
      </>
    );
  }

  return (
    <div className="workspace">
      <aside className="side">
        <nav className="lg-glass nav">
          <Picker label="课程" items={places} value={admin || view.binding ? null : course?.id ?? HOME}
            onChange={(id) => { setCourseId(id); setView({}); }} />
        </nav>
        <Menu label={<><Icon name="user" /><span>{account.username}</span></>} name={`账号：${account.username}`}>
          {account.up366Uids.map((value) => (
            <button className="ghost" key={value} aria-pressed={value === uid} onClick={() => selectAccount(value)}>天学网 UID {value}</button>
          ))}
          {uid && <button className="ghost" onClick={() => setView({ corrections: true })}>错题订正</button>}
          {uid && <button className="ghost" onClick={() => setView({ binding: { uid } })}>更新会话</button>}
          <button className="ghost" onClick={() => setView({ binding: {} })}>{uid ? '绑定其他账号' : '绑定天学网账号'}</button>
          <hr />
          {account.isAdmin && <button className="ghost" onClick={() => setView({ admin: true })}>用户管理</button>}
          <button className="ghost" disabled={loggingOut} onClick={logout}>退出登录</button>
        </Menu>
        {error && <p className="assignment-error" role="alert">{error}</p>}
      </aside>
      {content()}
    </div>
  );
}

export default function App() {
  const [account, setAccount] = useState(undefined);
  const [attempt, setAttempt] = useState(0);
  const load = useCallback((signal) => api.currentAccount(signal), [attempt]);
  const session = useRequest(account === undefined ? load : null);
  const stage = useRef(null);

  useEffect(() => mountWater(stage.current), []);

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
    <main className="lg-stage" ref={stage}>
      {account === undefined && (
        session?.error && session.status !== 401
          ? <Failure message={session.error} onRetry={() => setAttempt((value) => value + 1)} />
          : <p className="list-message" role="status">正在检查登录状态…</p>
      )}
      {account === null && <AccountForm onLogin={setAccount} />}
      {account && <Workspace account={account}
        onAccount={(profile) => setAccount((current) => current === account ? profile : current)}
        onLogout={() => setAccount(null)} />}
    </main>
  );
}
