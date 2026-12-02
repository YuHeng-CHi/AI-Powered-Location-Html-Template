// ============================================================
// core/dom.js · DOM 小工具（ES Module）
// 统一各页面的 $ / $$ / esc，避免每个文件重复实现。
// ============================================================

export const $ = (selector, root = document) => root.querySelector(selector);
export const $$ = (selector, root = document) => Array.from(root.querySelectorAll(selector));

/** HTML 转义：所有插入 innerHTML 的用户数据都必须过它 */
export function esc(value) {
  return String(value == null ? "" : value)
    .replace(/&/g, "&amp;")
    .replace(/</g, "&lt;")
    .replace(/>/g, "&gt;")
    .replace(/"/g, "&quot;");
}

/** 事件委托：容器上绑一次，按选择器分发 */
export function on(root, event, selector, handler) {
  root.addEventListener(event, (ev) => {
    const target = ev.target.closest(selector);
    if (target && root.contains(target)) handler(ev, target);
  });
}
