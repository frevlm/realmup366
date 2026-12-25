import React, { useState } from 'react';
import { api } from '../api.js';

export function AccountForm({ onLogin }) {
  const [registering, setRegistering] = useState(false);
  const [pending, setPending] = useState(false);
  const [error, setError] = useState('');

  async function submit(event) {
    event.preventDefault();
    const form = event.currentTarget;
    const values = new FormData(form);
    const credentials = { username: values.get('username').trim(), password: values.get('password') };
    form.elements.password.value = '';
    setPending(true);
    setError('');
    try {
      await (registering ? api.register(credentials) : api.login(credentials));
      onLogin(await api.currentAccount());
    } catch (failure) {
      setError(failure.message);
    } finally {
      setPending(false);
    }
  }

  return (
    <section className="card account-card">
      <h1>UP366 作业中心</h1>
      <form className="account-form" onSubmit={submit}>
        <label htmlFor="account-username">用户名</label>
        <input id="account-username" name="username" className="field-input" autoComplete="username"
          autoCapitalize="none" spellCheck={false} required minLength={3} maxLength={32}
          pattern="[A-Za-z0-9_]+" placeholder={registering ? '3–32 位字母、数字或下划线' : undefined} />
        <label htmlFor="account-password">本站密码</label>
        <input key={registering} id="account-password" name="password" className="field-input"
          type="password" autoComplete={registering ? 'new-password' : 'current-password'}
          required maxLength={128} minLength={registering ? 12 : undefined}
          placeholder={registering ? '至少 12 位' : undefined} />
        {error && <div className="assignment-error" role="alert">{error}</div>}
        <div className="button-row">
          <button className="btn btn-primary" type="submit" disabled={pending}>
            {pending ? '正在提交…' : registering ? '注册' : '登录'}
          </button>
          <button className="btn" type="button" disabled={pending} onClick={() => {
            setRegistering((value) => !value);
            setError('');
          }}>{registering ? '返回登录' : '创建账号'}</button>
        </div>
      </form>
    </section>
  );
}

export function BindForm({ uid, onCancel, onBound }) {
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
      onBound(await api.bindUp366(cookie));
    } catch (failure) {
      setError(failure.message);
    } finally {
      setPending(false);
    }
  }

  return (
    <section className="card account-card">
      <h2>{uid ? '更新天学网会话' : '绑定天学网账号'}</h2>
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
          <button className="btn btn-primary" type="submit" disabled={pending}>
            {pending ? '正在验证…' : uid ? '验证并更新' : '验证并绑定'}
          </button>
          {uid && <button className="btn" type="button" disabled={pending} onClick={onCancel}>取消</button>}
        </div>
      </form>
    </section>
  );
}
