import React, { useState } from 'react';
import { api } from '../api.js';
import { flowTo } from '../water.js';

export function Up366Form({ onSuccess, onAlternative, onCancel, uid }) {
  const [pending, setPending] = useState(false);
  const [error, setError] = useState('');

  async function submit(event) {
    event.preventDefault();
    if (pending) return;
    const form = event.currentTarget;
    const values = new FormData(form);
    const credentials = { username: values.get('username').trim(), password: values.get('password') };
    form.elements.password.value = '';
    setPending(true);
    setError('');
    try {
      const profile = await api.bindNativeUp366(credentials, uid);
      onSuccess(profile);
    } catch (failure) {
      setError(failure.message);
    } finally {
      setPending(false);
    }
  }

  return (
    <section className="lg-glass account-card">
      <h2>{uid ? `更新天学网会话（UID ${uid}）` : '绑定天学网账号'}</h2>
      <form className="account-form" onSubmit={submit}>
        <label htmlFor="up366-username">天学网账号或手机号</label>
        <input id="up366-username" name="username" className="field-input" autoComplete="username"
          autoCapitalize="none" spellCheck={false} required maxLength={120} disabled={pending} />
        <label htmlFor="up366-password">天学网密码</label>
        <input id="up366-password" name="password" className="field-input" type="password"
          autoComplete="current-password" required maxLength={60} disabled={pending} />
        {error && <div className="assignment-error" role="alert">{error}</div>}
        <div className="button-row">
          <button className="lg-liquid btn-liquid" ref={flowTo} type="submit" disabled={pending} aria-busy={pending}>
            {pending ? '正在登录天学网账号…' : uid ? '登录并更新' : '登录并绑定'}
          </button>
          <button className="ghost" type="button" disabled={pending} onClick={onAlternative}>
            使用 Cookie
          </button>
          {onCancel && <button className="ghost" type="button" disabled={pending} onClick={onCancel}>取消</button>}
        </div>
      </form>
    </section>
  );
}

// Accounts live in realtudy; its sign-in page sends people back here.
export function AccountForm() {
  const signIn = `https://study.revlm.com/login?${new URLSearchParams({ next: window.location.href })}`;
  return (
    <div className="login">
      <h1>UP366 作业中心</h1>
      <section className="lg-glass account-card">
        <p>本站和 realtudy 用同一个账号。登录后会回到这里，错题也会自动送进 realtudy 复习。</p>
        <div className="button-row">
          <a className="lg-liquid btn-liquid" ref={flowTo} href={signIn}>用 realtudy 账号登录</a>
        </div>
      </section>
    </div>
  );
}

export function BindForm({ uid, onCancel, onSuccess, onAlternative }) {
  const [pending, setPending] = useState(false);
  const [error, setError] = useState('');

  async function submit(event) {
    event.preventDefault();
    const form = event.currentTarget;
    const cookie = new FormData(form).get('cookie').trim();
    form.reset();
    setPending(true);
    setError('');
    try {
      onSuccess(await api.bindUp366(cookie, uid));
    } catch (failure) {
      setError(failure.message);
    } finally {
      setPending(false);
    }
  }

  return (
    <section className="lg-glass account-card">
      <h2>{uid ? `更新天学网会话（UID ${uid}）` : '绑定天学网账号'}</h2>
      <ol className="binding-steps">
        <li>打开 <a href="https://student.up366.cn/" target="_blank" rel="noreferrer">天学网学生端</a>，登录自己的账号。</li>
        <li>在浏览器开发者工具的「网络」面板中刷新页面，打开发往 <code>user-api.up366.cn</code> 的 <code>currentuser</code> 请求。</li>
        <li>复制「请求标头」中的 Cookie 值，粘贴到下方。</li>
      </ol>
      <form className="account-form" onSubmit={submit}>
        <label htmlFor="binding-cookie">天学网请求 Cookie</label>
        <input id="binding-cookie" name="cookie" className="field-input" type="password"
          autoComplete="off" spellCheck={false} maxLength={8192} required />
        {error && <div className="assignment-error" role="alert">{error}</div>}
        <div className="button-row">
          <button className="lg-liquid btn-liquid" ref={flowTo} type="submit" disabled={pending} aria-busy={pending}>
            {pending ? '正在验证…' : uid ? '验证并更新' : '验证并绑定'}
          </button>
          <button className="ghost" type="button" disabled={pending} onClick={onAlternative}>使用天学网账号</button>
          {onCancel && <button className="ghost" type="button" disabled={pending} onClick={onCancel}>取消</button>}
        </div>
      </form>
    </section>
  );
}
