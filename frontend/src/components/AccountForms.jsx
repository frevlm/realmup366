import React, { useEffect, useRef, useState } from 'react';
import { api } from '../api.js';
import { up366Captcha } from '../up366Captcha.js';
import { flowTo } from '../water.js';

export function Up366Form({ onSuccess, onAlternative, onCancel, uid }) {
  const [challenging, setChallenging] = useState(false);
  const [pending, setPending] = useState(false);
  const [error, setError] = useState('');
  const captchaFrame = useRef(null);
  const credentials = useRef(null);

  useEffect(() => {
    async function onCaptcha(event) {
      if (event.source !== captchaFrame.current?.contentWindow || event.origin !== 'null' || !credentials.current) return;
      const { type, token } = event.data ?? {};
      if (type === 'up366-captcha-error') {
        cancelChallenge();
        setError('无法加载天学网滑块验证，请重试');
        return;
      }
      if (type !== 'up366-captcha-solved' || typeof token !== 'string' || !token || token.length > 4096) return;

      const request = { ...credentials.current, captchaToken: token };
      cancelChallenge();
      setPending(true);
      try {
        const profile = await api.bindNativeUp366(request, uid);
        onSuccess(profile);
      } catch (failure) {
        setError(failure.message);
      } finally {
        setPending(false);
      }
    }

    window.addEventListener('message', onCaptcha);
    return () => window.removeEventListener('message', onCaptcha);
  }, [onSuccess, uid]);

  function cancelChallenge() {
    credentials.current = null;
    setChallenging(false);
  }

  function submit(event) {
    event.preventDefault();
    if (challenging || pending) return;
    const form = event.currentTarget;
    const values = new FormData(form);
    credentials.current = { username: values.get('username').trim(), password: values.get('password') };
    form.elements.password.value = '';
    setError('');
    setChallenging(true);
  }

  return (
    <section className="lg-glass account-card">
      <h2>{uid ? `更新天学网会话（UID ${uid}）` : '绑定天学网账号'}</h2>
      <form className="account-form" onSubmit={submit}>
        <label htmlFor="up366-username">天学网账号或手机号</label>
        <input id="up366-username" name="username" className="field-input" autoComplete="username"
          autoCapitalize="none" spellCheck={false} required maxLength={30} disabled={challenging || pending} />
        <label htmlFor="up366-password">天学网密码</label>
        <input id="up366-password" name="password" className="field-input" type="password"
          autoComplete="current-password" required maxLength={15} disabled={challenging || pending} />
        {challenging && <iframe ref={captchaFrame} className="account-captcha" title="天学网滑块验证"
          srcDoc={up366Captcha} sandbox="allow-scripts" />}
        {error && <div className="assignment-error" role="alert">{error}</div>}
        <div className="button-row">
          {challenging ? <button className="ghost" type="button" onClick={cancelChallenge}>取消验证</button> : (
            <>
              <button className="lg-liquid btn-liquid" ref={flowTo} type="submit" disabled={pending} aria-busy={pending}>
                {pending ? '正在验证天学网账号…' : uid ? '验证并更新' : '验证并绑定'}
              </button>
              <button className="ghost" type="button" disabled={pending} onClick={onAlternative}>
                使用 Cookie
              </button>
              {onCancel && <button className="ghost" type="button" disabled={pending} onClick={onCancel}>取消</button>}
            </>
          )}
        </div>
      </form>
    </section>
  );
}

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
    <div className="login">
      <h1>UP366 作业中心</h1>
      <section className="lg-glass account-card">
        <form className="account-form" onSubmit={submit}>
          <label htmlFor="account-username">本站用户名</label>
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
            <button className="lg-liquid btn-liquid" ref={flowTo} type="submit" disabled={pending} aria-busy={pending}>
              {pending ? '正在提交…' : registering ? '注册' : '登录'}
            </button>
            <button className="ghost" type="button" disabled={pending} onClick={() => {
              setRegistering((value) => !value);
              setError('');
            }}>{registering ? '返回登录' : '创建账号'}</button>
          </div>
        </form>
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
