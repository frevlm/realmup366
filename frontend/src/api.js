const BASE = '/api';

async function request(path, options = {}) {
  const { headers: extraHeaders, ...rest } = options;
  const res = await fetch(`${BASE}${path}`, {
    ...rest,
    headers: {
      ...(rest.body ? { 'Content-Type': 'application/json' } : {}),
      ...(rest.method === 'POST' ? { 'X-UP366-Request': '1' } : {}),
      ...(extraHeaders || {}),
    },
  });
  const text = await res.text();
  let data = null;
  try {
    data = text ? JSON.parse(text) : null;
  } catch {
    if (res.ok) throw new Error('服务返回的内容不是 JSON');
    data = null;
  }
  if (!res.ok) {
    if (res.status === 401 && (data?.code === 'session_required' || path.startsWith('/up366/') ||
      /^\/reports\/\d+$/.test(path))) {
      window.dispatchEvent(new Event('up366:session-expired'));
    }
    const error = new Error(data?.error || `HTTP ${res.status}`);
    error.status = res.status;
    throw error;
  }
  return data;
}

async function download(url) {
  const res = await fetch(url, { mode: 'same-origin' });
  if (!res.ok) {
    if (res.status === 401) window.dispatchEvent(new Event('up366:session-expired'));
    const data = await res.json().catch(() => null);
    throw new Error(data?.error || 'HTTP ' + res.status);
  }
  const disposition = res.headers.get('Content-Disposition') || '';
  const filename = decodeURIComponent(/filename\*=UTF-8''([^;]+)/i.exec(disposition)?.[1] || 'up366');
  const objectUrl = URL.createObjectURL(await res.blob());
  const link = document.createElement('a');
  link.href = objectUrl;
  link.download = filename;
  document.body.append(link);
  link.click();
  link.remove();
  setTimeout(() => URL.revokeObjectURL(objectUrl), 1000);
}

const post = (path, body) => request(path, { method: 'POST', body: JSON.stringify(body) });
const bindingQuery = (up366Uid) => up366Uid ? `?${new URLSearchParams({ up366Uid })}` : '';

export const api = {
  currentAccount: (signal) => request('/account', { signal }),
  register: (credentials) => post('/account/register', credentials),
  login: (credentials) => post('/account/login', credentials),
  bindNativeUp366: (credentials, uid) => post(`/account/up366/bind${bindingQuery(uid)}`, credentials),
  logout: () => post('/account/logout'),
  listUsers: (query, offset, signal) =>
    request(`/admin/users?${new URLSearchParams({ q: query, offset })}`, { signal }),
  manageUser: (id, action) => post(`/admin/users/${id}/action`, { action }),
  bindUp366: (cookie, uid) => post(`/account/up366${bindingQuery(uid)}`, { cookie }),
  getReport: (id, signal) => request(`/reports/${id}`, { signal }),
  listCourses: (uid, signal) => request(`/up366/courses${bindingQuery(uid)}`, { signal }),
  listAssignments: (params, signal) =>
    request(`/up366/assignments?${new URLSearchParams(params)}`, { signal }),
  openAssignment: (up366Uid, courseId, studyTaskId, signal) =>
    request(`/up366/assignments/import?${new URLSearchParams({ up366Uid, courseId, studyTaskId })}`,
      { method: 'POST', signal }),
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
