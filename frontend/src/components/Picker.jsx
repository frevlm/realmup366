import React, { useEffect, useRef } from 'react';
import { flowTo } from '../water.js';

// 液滴的头先到、尾随后，刚度和阻尼取自设计系统的 spring-head / spring-tail
const SPRINGS = [[180, 26], [60, 15]];
const still = window.matchMedia('(prefers-reduced-motion: reduce)');

export function Picker({ label, items, value, onChange, disabled }) {
  const box = useRef(null);
  const drop = useRef(null);
  const move = useRef(null);

  useEffect(() => {
    const ends = SPRINGS.map(() => [{ at: 0, speed: 0 }, { at: 0, speed: 0 }]);
    let frame = 0;
    let last = 0;

    function step(now, jump) {
      if (!box.current || !drop.current) return;
      const item = box.current.querySelector('[aria-pressed="true"]');
      drop.current.hidden = !item;
      if (!item) return;
      const goal = [item.offsetLeft, item.offsetTop];
      const dt = Math.min(0.033, (now - last) / 1000);
      let moving = false;
      last = now;
      ends.forEach((axes, end) => axes.forEach((axis, i) => {
        const [stiffness, damping] = SPRINGS[end];
        axis.speed += (stiffness * (goal[i] - axis.at) - damping * axis.speed) * dt;
        axis.at += axis.speed * dt;
        if (jump || Math.abs(goal[i] - axis.at) + Math.abs(axis.speed) < 0.5) {
          axis.at = goal[i];
          axis.speed = 0;
        } else moving = true;
      }));
      const [[headX, headY], [tailX, tailY]] = ends.map((axes) => axes.map((axis) => axis.at));
      Object.assign(drop.current.style, {
        left: `${Math.min(headX, tailX)}px`,
        top: `${Math.min(headY, tailY)}px`,
        width: `${Math.abs(headX - tailX) + item.offsetWidth}px`,
        height: `${Math.abs(headY - tailY) + item.offsetHeight}px`,
      });
      frame = moving ? requestAnimationFrame(step) : 0;
    }

    move.current = (jump) => {
      if (!box.current || !drop.current || !box.current.offsetWidth) return;
      cancelAnimationFrame(frame);
      last = performance.now();
      step(last, jump || still.matches);
      if (drop.current && !drop.current.hidden) flowTo(drop.current);
    };
    if (!box.current) return;
    const resize = new ResizeObserver(() => move.current?.(true));
    resize.observe(box.current);
    return () => {
      resize.disconnect();
      cancelAnimationFrame(frame);
    };
  }, []);

  useEffect(() => move.current?.(false), [value, items]);

  return (
    <div className="picker" ref={box} role="group" aria-label={label}>
      <span className="lg-liquid" ref={drop} aria-hidden="true" />
      {items.map((item) => (
        <button key={item.id} type="button" aria-pressed={item.id === value} disabled={disabled}
          onClick={() => onChange(item.id)}>{item.name}</button>
      ))}
    </div>
  );
}
