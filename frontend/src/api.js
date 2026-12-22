const BASE = '/api';

async function request(path, options = {}) {
  const { headers: extraHeaders, ...rest } = options;
  const apiKey = typeof localStorage !== 'undefined' ? localStorage.getItem('up366_api_key') : null;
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

export const api = {
  overview: () => request('/overview'),
  createReport: (payload) => request('/reports', { method: 'POST', body: JSON.stringify(payload) }),
  importHtml: (payload) =>
    request('/reports/import-html', { method: 'POST', body: JSON.stringify(payload) }),
  reformatAll: () => request('/admin/reformat', { method: 'POST' }),
  formattedExportUrl: (format, { kind = '', wrong = false } = {}) =>
    `${BASE}/exports/formatted?format=${format}&kind=${encodeURIComponent(kind)}&wrong=${wrong ? 1 : 0}`,
};
