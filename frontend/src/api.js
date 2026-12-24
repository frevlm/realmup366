const BASE = '/api';

export function getApiKey() {
  return typeof localStorage !== 'undefined' ? localStorage.getItem('up366_api_key') : null;
}

async function request(path, options = {}) {
  const { headers: extraHeaders, ...rest } = options;
  const apiKey = getApiKey();
  const res = await fetch(`${BASE}${path}`, {
    ...rest,
    headers: {
      ...(rest.body ? { 'Content-Type': 'application/json' } : {}),
      ...(apiKey ? { 'X-API-Key': apiKey } : {}),
      ...(extraHeaders || {}),
    },
  });
  const text = await res.text();
  let data = null;
  try {
    data = text ? JSON.parse(text) : null;
  } catch {
    data = { error: text };
  }
  if (!res.ok) {
    throw new Error(data?.error || `HTTP ${res.status}`);
  }
  return data;
}

async function download(url, apiKey) {
  const res = await fetch(url, {
    mode: 'same-origin',
    headers: { 'X-API-Key': apiKey },
  });
  if (!res.ok) {
    const data = await res.json().catch(() => null);
    throw new Error(data?.error || 'HTTP ' + res.status);
  }
  const disposition = res.headers.get('Content-Disposition') || '';
  const filename = /(?:^|;)\s*filename="([^"]+)"/i.exec(disposition)?.[1] || 'up366';
  const objectUrl = URL.createObjectURL(await res.blob());
  const link = document.createElement('a');
  link.href = objectUrl;
  link.download = filename;
  document.body.append(link);
  link.click();
  link.remove();
  setTimeout(() => URL.revokeObjectURL(objectUrl), 1000);
}

export const api = {
  overview: () => request('/overview'),
  createReport: (payload) => request('/reports', { method: 'POST', body: JSON.stringify(payload) }),
  importHtml: (payload) =>
    request('/reports/import-html', { method: 'POST', body: JSON.stringify(payload) }),
  reformatAll: () => request('/admin/reformat', { method: 'POST' }),
  download,
  formattedExportUrl: (format, { kind = '', wrong = false } = {}) =>
    `${BASE}/exports/formatted?format=${format}&kind=${encodeURIComponent(kind)}&wrong=${wrong ? 1 : 0}`,
};
