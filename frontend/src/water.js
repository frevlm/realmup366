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
