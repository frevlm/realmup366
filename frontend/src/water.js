import './liquid-glass/bundle.js';

let water = null;

// 不支持 WebGL2 时 mount 返回 null，页面保留 CSS 外观
export function mountWater(stage) {
  water ??= window.LiquidGlass.mount(stage);
}

// 让水流向当前焦点
export function flowTo(element) {
  if (element) water?.focus(element);
}

// 入口页打开时播一次加载：舞台先空着，等“正在加载…”都没了（最多 8 秒）再画线
export function playLoad(stage) {
  const until = performance.now() + 8000;
  water?.load(new Promise(function check(done) {
    if (!stage.querySelector('.list-message[role=status]') || performance.now() > until) done();
    else requestAnimationFrame(() => check(done));
  }));
}
