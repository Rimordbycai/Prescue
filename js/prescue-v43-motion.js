/* PRESCUE V4.3 — Visual motion only */
(() => {
  'use strict';

  const root = document.getElementById('v43App');
  const nav = document.querySelector('.sidebar .side-nav');

  if (!root || !nav || document.documentElement.dataset.v43MotionInstalled) return;

  document.documentElement.dataset.v43MotionInstalled = '1';

  const links = [...nav.querySelectorAll('a[data-nav]')];
  const reduced = window.matchMedia('(prefers-reduced-motion: reduce)');

  const glider = document.createElement('span');
  glider.className = 'v43-nav-glider';
  glider.setAttribute('aria-hidden', 'true');
  nav.prepend(glider);

  function moveGlider() {
    const selected = nav.querySelector('.nav-link.active') || links[0];
    if (!selected) return;

    const parent = nav.getBoundingClientRect();
    const target = selected.getBoundingClientRect();

    glider.style.width = `${Math.round(target.width)}px`;
    glider.style.height = `${Math.round(target.height)}px`;
    glider.style.transform =
      `translate3d(${Math.round(target.left-parent.left)}px,` +
      `${Math.round(target.top-parent.top)}px,0)`;
  }

  requestAnimationFrame(() => {
    moveGlider();
    requestAnimationFrame(() => nav.classList.add('v43-nav-ready'));
  });

  function update() {
    requestAnimationFrame(() => {
      moveGlider();

      const bread = document.getElementById('breadcrumbTitle');
      if (bread && !reduced.matches) {
        bread.classList.remove('v43-breadcrumb-tick');
        void bread.offsetWidth;
        bread.classList.add('v43-breadcrumb-tick');
      }
    });
  }

  window.addEventListener('hashchange', update);

  links.forEach(a => {
    a.addEventListener('click', () => requestAnimationFrame(update));
  });

  window.addEventListener('resize', () => requestAnimationFrame(moveGlider), {
    passive: true
  });

  if ('ResizeObserver' in window) {
    new ResizeObserver(() => requestAnimationFrame(moveGlider)).observe(nav);
  }

  // Preset feedback only — never sends hardware commands.
  root.querySelectorAll('.v43-preset').forEach(btn => {
    btn.addEventListener('click', () => {
      if (reduced.matches) return;

      btn.classList.remove('v43-preset-press');
      void btn.offsetWidth;
      btn.classList.add('v43-preset-press');
    });

    btn.addEventListener('animationend', () => {
      btn.classList.remove('v43-preset-press');
    });
  });

  // Reveal each panel once, without re-animating live telemetry updates.
  if (!reduced.matches && 'IntersectionObserver' in window) {
    const targets = [
      ...root.querySelectorAll(
        '.v43-section-heading,.v43-presets,.v43-metrics,' +
        '.v43-graph-grid>.v43-panel,.v43-result-grid>.v43-panel,' +
        '.v43-summary-cards,.v43-table-wrap,.v43-stat-table'
      )
    ];

    const observer = new IntersectionObserver(entries => {
      entries.forEach(entry => {
        if (entry.isIntersecting) {
          entry.target.classList.add('v43-visible');
          observer.unobserve(entry.target);
        }
      });
    }, {
      rootMargin: '0px 0px -5% 0px',
      threshold: 0.03
    });

    targets.forEach(target => {
      const rect = target.getBoundingClientRect();

      if (rect.top < window.innerHeight * .95) {
        target.classList.add('v43-visible');
      } else {
        target.classList.add('v43-reveal');
        observer.observe(target);
      }
    });
  }
})();
