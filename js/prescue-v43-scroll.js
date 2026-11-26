/* PRESCUE V4.3 — Scroll card reveal */

(() => {
  "use strict";

  const root = document.getElementById("v43App");
  if (!root || window.__prescueScrollInstalled) return;

  window.__prescueScrollInstalled = true;

  if (
    window.matchMedia("(prefers-reduced-motion: reduce)").matches ||
    !("IntersectionObserver" in window)
  ) return;

  const selector = [
    ".v43-preset",
    ".v43-metric",
    ".v43-panel",
    ".v43-summary-cards > div",
    ".v43-table-wrap",
    ".v43-stat-table"
  ].join(",");

  const cards = [...root.querySelectorAll(selector)];

  const observer = new IntersectionObserver(entries => {
    entries.forEach(entry => {
      if (!entry.isIntersecting) return;

      const card = entry.target;

      card.classList.add("v43-scroll-visible");
      observer.unobserve(card);
    });
  }, {
    threshold: 0.08,
    rootMargin: "0px 0px -35px 0px"
  });

  cards.forEach(card => {
    // Card yang sudah terlihat saat halaman dibuka
    // tetap langsung tampil.
    const rect = card.getBoundingClientRect();

    if (rect.top < window.innerHeight - 35) return;

    // Hindari konflik dengan scroll reveal sebelumnya.
    card.classList.remove("v43-reveal");

    const siblings = [...card.parentElement.children]
      .filter(el => el.matches(selector));

    const index = siblings.indexOf(card);

    const delay = Math.min(Math.max(index, 0), 5) * 80;

    card.style.setProperty(
      "--v43-reveal-delay",
      `${delay}ms`
    );

    card.classList.add("v43-scroll-pending");

    card.addEventListener("transitionend", event => {
      if (
        event.target !== card ||
        event.propertyName !== "transform"
      ) return;

      // Lepas class setelah animasi selesai
      // agar efek hover tetap bekerja.
      card.classList.remove(
        "v43-scroll-pending",
        "v43-scroll-visible"
      );

      card.style.removeProperty("--v43-reveal-delay");
    }, { once: true });

    observer.observe(card);
  });

  console.log(
    "[PRESCUE] Smooth scroll reveal enabled:",
    cards.length,
    "cards"
  );
})();
