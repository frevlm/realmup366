import React, { useEffect, useRef } from 'react';

const PATHS = {
  back: 'M19 12H5m6-6-6 6 6 6',
  previous: 'm15 6-6 6 6 6',
  next: 'm9 6 6 6-6 6',
  down: 'm6 9 6 6 6-6',
  search: 'm20 20-4.5-4.5M17.5 11a6.5 6.5 0 1 1-13 0 6.5 6.5 0 0 1 13 0',
  user: 'M5 20a7 7 0 0 1 14 0M16 8a4 4 0 1 1-8 0 4 4 0 0 1 8 0',
  refresh: 'M20 5v5h-5M4 19v-5h5M5.5 9.5a7 7 0 0 1 11.7-2.4L20 10M4 14l2.8 2.9a7 7 0 0 0 11.7-2.4',
};

export function Icon({ name }) {
  return <svg className="lg-icon" viewBox="0 0 24 24" aria-hidden="true"><path d={PATHS[name]} /></svg>;
}

export function IconButton({ icon, label, ...props }) {
  return <button className="ghost icon" type="button" aria-label={label} title={label} {...props}><Icon name={icon} /></button>;
}

export function Menu({ label, name, busy, children }) {
  const menu = useRef(null);

  useEffect(() => {
    function close(event) {
      if (!menu.current?.open) return;
      if (event.key === 'Escape') menu.current.firstChild?.focus();
      else if (event.type === 'keydown' || menu.current.contains(event.target)) return;
      menu.current.open = false;
    }
    document.addEventListener('pointerdown', close);
    document.addEventListener('keydown', close);
    return () => {
      document.removeEventListener('pointerdown', close);
      document.removeEventListener('keydown', close);
    };
  }, []);

  return (
    <details className="menu" ref={menu}>
      <summary className="ghost" aria-label={name} aria-busy={busy}>{label}<Icon name="down" /></summary>
      <div className="menu-list" onClick={() => { if (menu.current) menu.current.open = false; }}>{children}</div>
    </details>
  );
}
