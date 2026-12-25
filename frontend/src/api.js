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
    if (res.ok) throw new Error('服务返回的内容不是 JSON');
    data = { error: text };
  }
  if (!res.ok) {
    const error = new Error(data?.error || `HTTP ${res.status}`);
    error.status = res.status;
    throw error;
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
  getReport: (id, signal) => request(`/reports/${id}`, { signal }),
  listCourses: (signal) => request('/up366/courses', { signal }),
  listAssignments: (params, signal) =>
    request(`/up366/assignments?${new URLSearchParams(params)}`, { signal }),
  openAssignment: (courseId, studyTaskId) =>
    request(`/up366/assignments/import?${new URLSearchParams({ courseId, studyTaskId })}`, { method: 'POST' }),
  reportExportUrl: (id, format, onlyWrong) =>
    `${BASE}/reports/${id}/export?${new URLSearchParams({ format, scope: onlyWrong ? 'wrong' : 'all' })}`,
  overview: () => request('/overview'),
  createReport: (payload) => request('/reports', { method: 'POST', body: JSON.stringify(payload) }),
  importHtml: (payload) =>
    request('/reports/import-html', { method: 'POST', body: JSON.stringify(payload) }),
  reformatAll: () => request('/admin/reformat', { method: 'POST' }),
  download,
  formattedExportUrl: (format, { kind = '', wrong = false } = {}) =>
    `${BASE}/exports/formatted?format=${format}&kind=${encodeURIComponent(kind)}&wrong=${wrong ? 1 : 0}`,
};
