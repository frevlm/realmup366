/**
 * Generates a one-shot browser Console / Bookmarklet collector snippet that runs
 * on https://report1.up366.cn/, expands all collapsible analysis blocks, collects
 * structured questions (no PII, no cookies/tokens), and POSTs directly to this server.
 */
export function buildCollectorSnippet(origin = window.location.origin) {
  const endpoint = `${origin}/api/reports`;
  return `(async () => {
  const clean = (s) => (s || '').replace(/\\u00a0/g, ' ').replace(/[ \\t]+/g, ' ').trim();
  const num = (s) => { const m = (s || '').match(/(-?\\d+(?:\\.\\d+)?)/); return m ? parseFloat(m[1]) : null; };
  const boxes = [...document.querySelectorAll('.container-analysis')];
  let clicked = 0;
  for (const b of boxes) {
    if (!b.querySelector('.data-content')) { b.querySelector('.data-title')?.click(); clicked++; }
  }
  if (clicked > 0) {
    for (let i = 0; i < 30; i++) {
      await new Promise((r) => setTimeout(r, 100));
      if (![...document.querySelectorAll('.container-analysis')].some((b) => !b.querySelector('.data-content'))) break;
    }
  }
  const ser = (el, withMy) => {
    const blanks = [];
    const walk = (n) => {
      if (!n) return '';
      if (n.nodeType === 3) return n.textContent || '';
      if (n.nodeType !== 1) return '';
      if (n.classList.contains('u3-input')) {
        const idx = clean(n.querySelector('.u3-input__prepead')?.textContent);
        const val = (n.querySelector('input.u3-input__content--input')?.value || '').trim();
        const st = n.classList.contains('is-right') ? 'right' : n.classList.contains('is-error') ? 'error' : 'unknown';
        blanks.push({ index: idx, value: val, status: st });
        if (!withMy) return idx ? ' ____(' + idx + ')____ ' : ' ________ ';
        const mk = st === 'right' ? ' ✓' : st === 'error' ? ' ✗' : '';
        return ' [' + (idx ? idx + ': ' : '') + (val || '未作答') + mk + '] ';
      }
      if (n.tagName === 'BR') return '\\n';
      if (n.tagName === 'IMG') return n.classList.contains('icon_student_answer') ? '' : '\\n![题图](' + (n.getAttribute('src') || '') + ')\\n';
      let s = ''; for (const c of n.childNodes) s += walk(c);
      return (n.tagName === 'P' || n.tagName === 'DIV') ? (s.trim() ? s.trim() + '\\n\\n' : '') : s;
    };
    return { text: walk(el).replace(/\\n{3,}/g, '\\n\\n').trim(), blanks };
  };
  const rich = (el) => {
    if (!el) return '';
    const c = el.cloneNode(true);
    c.querySelectorAll('br').forEach((b) => b.replaceWith('\\n'));
    c.querySelectorAll('p,div').forEach((b) => { if (b !== c) b.append('\\n'); });
    return clean(c.textContent).replace(/\\n{2,}/g, '\\n');
  };
  const title = clean(document.querySelector('.header .back .back-dest')?.textContent) || document.title || '天学网练习报告';
  const hp = new URLSearchParams((location.hash.split('?')[1] || ''));
  const sourceKey = hp.get('studyTaskId') || hp.get('taskId') || (location.pathname + location.hash.split('?')[0] + ':' + title);
  const sourceUrl = location.origin + location.pathname + location.hash.split('?')[0];
  const sections = []; let cur = null;
  for (const item of document.querySelectorAll('.ques-answer-list > .ques-answer-item')) {
    const h = item.querySelector(':scope > .question-stem b.stem_content');
    if (h && !item.querySelector(':scope > .container__single-question')) {
      cur = { title: clean(h.textContent), questions: [] }; sections.push(cur); continue;
    }
    const card = item.querySelector(':scope > .container__single-question');
    if (!card) continue;
    if (!cur) { cur = { title: '题目', questions: [] }; sections.push(cur); }
    const left = card.querySelector('.wrapper-row.tile-info .col-left');
    const qnum = clean(left?.querySelector('.info-item.primary span')?.textContent);
    const badges = [...(left?.querySelectorAll('.info-item:not(.primary)') || [])].map((x) => clean(x.textContent)).filter(Boolean);
    const stLine = card.querySelector('.wrapper-row.statistics .question-statistics .data-line');
    const scoreText = clean(stLine?.querySelector('.data.data-2')?.textContent);
    const knowledgeText = clean(stLine?.querySelector('.data:not(.data-2)')?.textContent);
    const stemEl = card.querySelector('.wrapper-row .topicOfDry .u3-question-text__question--text') || card.querySelector('.wrapper-row:not(.row-analysis) .u3-question-text__question--text');
    const s1 = stemEl ? ser(stemEl, true) : { text: '', blanks: [] };
    const s0 = stemEl ? ser(stemEl, false) : { text: '', blanks: [] };
    const options = [...card.querySelectorAll('.wrapper-row .option-item .u3-option')].map((o) => ({
      label: clean(o.querySelector('.u3-option__label')?.textContent),
      content: rich(o.querySelector('.u3-option__content .u3-question-text__question--text')),
    })).filter((o) => o.label || o.content);
    let answer = '', analysis = '';
    card.querySelectorAll('.container-analysis .data-content .row-content').forEach((r) => {
      const lb = clean(r.querySelector('.col-label span')?.textContent);
      const tx = rich(r.querySelector('.col-content .text-content .u3-question-text__question--text'));
      if (lb.includes('答案')) answer = tx; else if (lb.includes('解析')) analysis = tx;
    });
    const fullScore = num(badges[1]); const score = num(scoreText);
    const isWrong = s1.blanks.some((b) => b.status === 'error') || (score !== null && fullScore !== null && score < fullScore);
    cur.questions.push({ number: qnum, type: badges[0] || '', fullScoreText: badges[1] || '', fullScore, score, scoreText, knowledgeText, isWrong, stem: s1.text, stemBlank: s0.text, blanks: s1.blanks, options, answer, analysis });
  }
  const payload = { sourceKey, title, sourceUrl, sections };
  const res = await fetch('${endpoint}', { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify(payload) });
  const data = await res.json();
  if (!res.ok) throw new Error(data.error || res.status);
  alert('已同步到 up366.revlm.com！报告 ID：' + data.id + '，共 ' + sections.reduce((a,s)=>a+s.questions.length,0) + ' 题');
})().catch((e) => alert('同步失败：' + e.message));`;
}
