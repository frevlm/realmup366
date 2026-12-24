import React, { useCallback, useEffect, useState } from 'react';
import { api, getApiKey } from './api.js';
import ImportModal from './components/ImportModal.jsx';

export default function App() {
  const [ov, setOv] = useState(null);
  const [showImport, setShowImport] = useState(false);
  const [reformatting, setReformatting] = useState(false);
  const [toast, setToast] = useState(null);

  const showToast = useCallback((msg, kind = 'info') => {
    setToast({ msg, kind });
    setTimeout(() => setToast(null), 3000);
  }, []);

  const refresh = useCallback(() => {
    api.overview().then(setOv).catch(() => setOv(null));
  }, []);

  const handleDownload = async (event) => {
    const apiKey = getApiKey();
    if (!apiKey) return;
    event.preventDefault();
    try {
      await api.download(event.currentTarget.href, apiKey);
    } catch (e) {
      showToast('下载失败：' + e.message, 'error');
    }
  };

  const handleReformat = useCallback(async () => {
    setReformatting(true);
    try {
      const res = await api.reformatAll();
      const count = res?.reformatted ?? res?.count;
      showToast(count != null ? `重格式化完成（${count} 题）` : '重格式化完成', 'success');
      refresh();
    } catch (e) {
      showToast(`重格式化失败：${e.message}`, 'error');
    } finally {
      setReformatting(false);
    }
  }, [refresh, showToast]);

  useEffect(() => {
    refresh();
    const id = setInterval(refresh, 5000);
    return () => clearInterval(id);
  }, [refresh]);

  const stats = ov?.stats || {};
  const wb = ov?.writeback || {};
  const pool = ov?.pool || {};
  const kinds = ov?.kinds || [];
  const runs = ov?.syncRuns || [];
  const files = ov?.files || [];
  const latest = runs[0] || null;
  const pct = latest?.total > 0 ? Math.min(100, Math.round((latest.processed / latest.total) * 100)) : 0;
  const totalQ = stats.questions || 1;

  return (
    <div style={{ maxWidth: 1080, margin: '0 auto', padding: '22px 24px 48px' }}>
      <header className="card" style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center', gap: 14, flexWrap: 'wrap' }}>
        <div>
          <div style={{ display: 'flex', alignItems: 'center', gap: 8 }}>
            <h1 style={{ margin: 0, fontSize: 20 }}>UP366 自动采集与格式化中心</h1>
            <span className="brand-badge">{ov ? `C++20 · libpg · ${ov.uptimeSec}s` : '离线'}</span>
          </div>
          <div style={{ fontSize: 12.5, color: '#64748b', marginTop: 4 }}>
            <span className={`status-dot${ov ? '' : ' offline'}`} />
            {latest?.status === 'running'
              ? `采集中：${latest.processed}/${latest.total} · ${latest.currentItem}`
              : latest ? `最近同步：${latest.status}（新增 ${latest.synced} / 跳过 ${latest.skipped} / 失败 ${latest.failed}）` : '等待首次自动采集'}
            {ov && ` · 连接池 ${pool.open}/${pool.idle} · 写回 ${wb.committed}（积压 ${wb.backlog}）`}
          </div>
        </div>
        <div style={{ display: 'flex', gap: 8, flexWrap: 'wrap' }}>
          <button className="btn btn-sm" disabled={reformatting} onClick={handleReformat}>
            {reformatting ? '重格式化中...' : '重格式化'}
          </button>
          <button className="btn btn-sm" onClick={refresh}>刷新</button>
          <button className="btn btn-primary btn-sm" onClick={() => setShowImport(true)}>+ 手动导入 / 采集脚本</button>
        </div>
      </header>

      <div className="stats-grid">
        <div className="stat-card"><div className="stat-label">已采集任务</div><div className="stat-value">{stats.reports ?? '—'}</div></div>
        <div className="stat-card"><div className="stat-label">已格式化题目</div><div className="stat-value">{stats.questions ?? '—'}</div></div>
        <div className="stat-card"><div className="stat-label">待复习错题</div><div className="stat-value danger">{stats.wrongQuestions ?? '—'}</div></div>
        <div className="stat-card"><div className="stat-label">自动产出文件</div><div className="stat-value">{files.length}</div></div>
      </div>

      <section className="card">
        <div style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center', marginBottom: 8 }}>
          <h2 style={{ margin: 0, fontSize: 16 }}>实时采集进度</h2>
          {latest && <span className={`q-badge${latest.status === 'error' ? ' wrong' : ''}`}>{latest.status} · {pct}%</span>}
        </div>
        {latest ? (
          <>
            <div style={{ height: 10, background: '#e2e8f0', borderRadius: 99, overflow: 'hidden', marginBottom: 10 }}>
              <div style={{ height: '100%', width: `${pct}%`, background: latest.status === 'error' ? '#dc2626' : '#2563eb', transition: 'width .25s' }} />
            </div>
            <div style={{ fontSize: 12.5, color: '#475569', display: 'flex', gap: 14, flexWrap: 'wrap', marginBottom: runs.length > 1 ? 10 : 0 }}>
              <span>进度 {latest.processed}/{latest.total}</span>
              <span>新增 {latest.synced}</span>
              <span>跳过 {latest.skipped}</span>
              <span style={{ color: latest.failed ? '#dc2626' : undefined }}>失败 {latest.failed}</span>
              {latest.currentItem && <span>当前：{latest.currentItem}</span>}
              {latest.message && <span>{latest.message}</span>}
            </div>
            {runs.length > 1 && (
              <div style={{ display: 'grid', gap: 4, borderTop: '1px solid #e2e8f0', paddingTop: 8 }}>
                {runs.slice(1, 6).map((r) => (
                  <div key={r.id} style={{ display: 'flex', justifyContent: 'space-between', fontSize: 12, color: '#64748b' }}>
                    <span>#{r.id} · {r.status} · {r.processed}/{r.total}（+{r.synced} / 跳过 {r.skipped} / 失败 {r.failed}）</span>
                    <span>{r.updatedAt}</span>
                  </div>
                ))}
              </div>
            )}
          </>
        ) : (
          <div style={{ fontSize: 13, color: '#64748b' }}>通过采集端上报进度或使用右上角「手动导入 / 采集脚本」同步后，状态会每 5 秒自动刷新在这里。</div>
        )}
      </section>

      <section className="card">
        <div style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center', flexWrap: 'wrap', gap: 8, marginBottom: 12 }}>
          <h2 style={{ margin: 0, fontSize: 16 }}>题型总览与按类型导出</h2>
          <div style={{ display: 'flex', gap: 6, flexWrap: 'wrap' }}>
            <a className="btn btn-primary btn-sm" href={api.formattedExportUrl('json')} onClick={handleDownload}>全部 JSON</a>
            <a className="btn btn-sm" href={api.formattedExportUrl('md')} onClick={handleDownload}>全部 MD</a>
            <a className="btn btn-sm" href={api.formattedExportUrl('tsv')} onClick={handleDownload}>全部 Anki TSV</a>
            <a className="btn btn-danger btn-sm" href={api.formattedExportUrl('md', { wrong: true })} onClick={handleDownload}>仅错题 MD</a>
            <a className="btn btn-danger btn-sm" href={api.formattedExportUrl('html', { wrong: true })} onClick={handleDownload}>仅错题 PDF(HTML)</a>
          </div>
        </div>
        {kinds.length === 0 ? (
          <div className="empty-state" style={{ padding: 24 }}>暂无已格式化题目</div>
        ) : (
          <div style={{ display: 'grid', gridTemplateColumns: 'repeat(auto-fill,minmax(260px,1fr))', gap: 10 }}>
            {kinds.map((k) => {
              const share = Math.round((k.total / totalQ) * 100);
              return (
                <div key={k.kind} style={{ border: '1px solid #e2e8f0', borderRadius: 9, padding: 12, background: '#f8fafc' }}>
                  <div style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'baseline' }}>
                    <strong>{k.label}</strong>
                    <span style={{ fontSize: 12, color: '#64748b' }}>{k.total} 题 ({share}%)</span>
                  </div>
                  <div style={{ height: 6, background: '#e2e8f0', borderRadius: 99, margin: '7px 0', overflow: 'hidden' }}>
                    <div style={{ height: '100%', width: `${share}%`, background: '#2563eb' }} />
                  </div>
                  <div style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center', fontSize: 12 }}>
                    <span style={{ color: k.wrong ? '#dc2626' : '#64748b' }}>错题 {k.wrong}</span>
                    <div style={{ display: 'flex', gap: 5 }}>
                      <a className="btn btn-sm" style={{ padding: '2px 7px', fontSize: 11.5 }} href={api.formattedExportUrl('json', { kind: k.kind })} onClick={handleDownload}>JSON</a>
                      <a className="btn btn-sm" style={{ padding: '2px 7px', fontSize: 11.5 }} href={api.formattedExportUrl('md', { kind: k.kind })} onClick={handleDownload}>MD</a>
                    </div>
                  </div>
                </div>
              );
            })}
          </div>
        )}
      </section>

      <section className="card">
        <h2 style={{ margin: '0 0 10px', fontSize: 16 }}>自动产出文件（{files.length}）</h2>
        {files.length === 0 ? <div style={{ fontSize: 13, color: '#64748b' }}>入库题目后自动生成全量 JSON / MD / HTML / TSV 及分题型文件。</div> : (
          <div style={{ display: 'grid', gridTemplateColumns: 'repeat(auto-fill,minmax(290px,1fr))', gap: 6 }}>
            {files.map((f) => (
              <div key={f.name} style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center', padding: '7px 10px', background: '#f8fafc', borderRadius: 7, fontSize: 12.5 }}>
                <span><code>{f.name}</code> <span style={{ color: '#64748b' }}>({f.size}B)</span></span>
                <a className="btn btn-sm" style={{ padding: '2px 8px', fontSize: 11.5 }} href={f.url} onClick={handleDownload}>下载</a>
              </div>
            ))}
          </div>
        )}
      </section>

      {showImport && <ImportModal onClose={() => setShowImport(false)} onToast={showToast} onImported={refresh} />}
      {toast && <div className={`toast ${toast.kind}`}>{toast.msg}</div>}
    </div>
  );
}
