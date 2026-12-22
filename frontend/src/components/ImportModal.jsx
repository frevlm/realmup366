import React, { useMemo, useState } from 'react';
import { api } from '../api.js';
import { buildCollectorSnippet } from '../collector.js';

export default function ImportModal({ onClose, onImported, onToast }) {
  const [tab, setTab] = useState('sync');
  const [rawText, setRawText] = useState('');
  const [title, setTitle] = useState('');
  const [tags, setTags] = useState('');
  const [busy, setBusy] = useState(false);

  const snippet = useMemo(() => buildCollectorSnippet(window.location.origin), []);
  const bookmarklet = useMemo(() => `javascript:${encodeURIComponent(snippet)}`, [snippet]);

  async function handleFile(e) {
    const f = e.target.files?.[0]; if (!f) return;
    setRawText(await f.text());
    if (!title) setTitle(f.name.replace(/\.(json|html|htm)$/i, ''));
    setTab(/\.html?$/i.test(f.name) ? 'html' : 'json');
  }

  async function handleSubmit() {
    if (!rawText.trim()) return onToast('请先粘贴内容或选择文件', 'error');
    setBusy(true);
    try {
      let res;
      if (tab === 'json') {
        const p = JSON.parse(rawText);
        if (title.trim()) p.title = title.trim();
        if (tags.trim()) p.tags = tags.trim();
        res = await api.createReport(p);
      } else {
        res = await api.importHtml({ html: rawText, title: title.trim(), tags: tags.trim() });
      }
      onToast(`导入成功 (#${res.id})`, 'success');
      onImported(res.id); onClose();
    } catch (e) { onToast(`导入失败：${e.message}`, 'error'); }
    finally { setBusy(false); }
  }

  return (
    <div className="modal-backdrop" onClick={onClose}>
      <div className="modal" onClick={(e) => e.stopPropagation()}>
        <div className="modal-header"><h2>导入 / 同步报告</h2><button className="btn btn-sm" onClick={onClose}>关闭</button></div>
        <div className="seg" style={{ marginBottom: 12 }}>
          <button className={tab === 'sync' ? 'active' : ''} onClick={() => setTab('sync')}>一键书签 / Console</button>
          <button className={tab === 'json' ? 'active' : ''} onClick={() => setTab('json')}>JSON</button>
          <button className={tab === 'html' ? 'active' : ''} onClick={() => setTab('html')}>HTML</button>
        </div>
        {tab === 'sync' ? (
          <div>
            <p style={{ fontSize: 13, color: '#475569', marginTop: 0 }}>在 <code>report1.up366.cn</code> 报告页点击书签或粘贴下方代码，通过 <code>POST /api/reports</code> 写入 <code>{window.location.host}</code>（若后端启用了 API Key 鉴权，请在请求头中附带可选的 <code>X-API-Key</code>）。</p>
            <div style={{ display: 'flex', gap: 8, marginBottom: 10, flexWrap: 'wrap' }}>
              <a className="btn btn-primary btn-sm" href={bookmarklet} onClick={(e) => { e.preventDefault(); onToast('请拖到书签栏使用', 'success'); }}>拖到书签栏：同步 UP366</a>
              <button className="btn btn-sm" onClick={() => navigator.clipboard.writeText(snippet).then(() => onToast('已复制 Console 同步代码', 'success'))}>复制同步代码</button>
            </div>
            <div className="code-box">{snippet}</div>
          </div>
        ) : (
          <div>
            <input type="file" accept=".json,.html,.htm" onChange={handleFile} />
            <div className="field-row">
              <input className="field-input" placeholder="标题（可选）" value={title} onChange={(e) => setTitle(e.target.value)} />
              <input className="field-input" placeholder="标签（可选）" value={tags} onChange={(e) => setTags(e.target.value)} />
            </div>
            <textarea className="textarea" placeholder={tab === 'json' ? '粘贴 JSON...' : '粘贴报告页 HTML...'} value={rawText} onChange={(e) => setRawText(e.target.value)} />
            <div style={{ display: 'flex', justifyContent: 'flex-end', gap: 8, marginTop: 10 }}>
              <button className="btn" onClick={onClose}>取消</button>
              <button className="btn btn-primary" disabled={busy} onClick={handleSubmit}>{busy ? '入库中...' : '解析并保存'}</button>
            </div>
          </div>
        )}
      </div>
    </div>
  );
}
