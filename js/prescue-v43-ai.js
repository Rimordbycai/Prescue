/* PRESCUE — AI Insight V2
   Ollama local; read-only; selected run only.
   Model never calculates or controls hardware.
*/
(() => {
  'use strict';

  const root = document.getElementById('v43App');
  const anchor = document.getElementById('results');

  if (!root || !anchor ||
      document.getElementById('v43AiInsight')) return;

  const section = document.createElement('section');
  section.id = 'v43AiInsight';
  section.className = 'v43-section';

  section.innerHTML = `
    <div class="ai-card">
      <div class="ai-head">
        <div class="ai-brand">
          <span class="ai-icon" aria-hidden="true">✦</span>
          <div>
            <h2 class="ai-title">PRESCUE AI Insight</h2>
            <p class="ai-subtitle">
              Analisis pengujian bench · Ollama llama3.2:3b
            </p>
          </div>
        </div>
        <button type="button" class="ai-btn" id="v43AiRun">
          ✦ Analisis dengan AI
        </button>
      </div>

      <div class="ai-metrics">
        <div class="ai-metric">
          <span class="ai-label">PRESET</span>
          <strong class="ai-value" id="aiPreset">—</strong>
          <span class="ai-unit">mmHg</span>
        </div>
        <div class="ai-metric">
          <span class="ai-label">HASIL OMRON</span>
          <strong class="ai-value" id="aiOmron">—</strong>
          <span class="ai-unit">mmHg</span>
        </div>
        <div class="ai-metric">
          <span class="ai-label">SELISIH SYS / DIA</span>
          <strong class="ai-value" id="aiDelta">—</strong>
          <span class="ai-unit">mmHg</span>
        </div>
      </div>

      <div class="ai-status">
        <span class="ai-status-dot"></span>
        <span id="aiStatus">Menunggu data run terpilih</span>
      </div>

      <div class="ai-message" id="aiMessage" role="status"
           aria-live="polite">
        Klik Analisis dengan AI untuk melihat interpretasi.
      </div>

      <div class="ai-insights" id="aiInsights" hidden>
        <article class="ai-insight">
          <h3>01 · Interpretasi hasil</h3>
          <p id="aiInterpretation"></p>
        </article>
        <article class="ai-insight">
          <h3>02 · Catatan teknis</h3>
          <p id="aiTechnical"></p>
        </article>
        <article class="ai-insight">
          <h3>03 · Rekomendasi</h3>
          <p id="aiRecommendation"></p>
        </article>
      </div>

      <p class="ai-foot">
        Interpretasi AI bersifat pendukung. Evaluasi bench
        prototipe, bukan bukti akurasi klinis atau sertifikasi.
        AI tidak mengendalikan ESP32.
      </p>
    </div>
  `;

  anchor.insertAdjacentElement('afterend', section);

  const el = id => document.getElementById(id);
  const text = id => el(id)?.textContent?.trim() || '';
  const btn = el('v43AiRun');
  const message = el('aiMessage');
  const insights = el('aiInsights');

  const pressure = value => {
    const match = value.match(
      /(\d{2,3})\s*\/\s*(\d{2,3})/
    );

    return match
      ? [Number(match[1]), Number(match[2])]
      : null;
  };

  const fmt = n => n > 0 ? `+${n}` : String(n);

  function collect() {
    const preset = pressure(text('v43ComparePreset'));
    const omron = pressure(text('v43OmronResult'));

    if (!preset || !omron) return null;

    const sys = omron[0] - preset[0];
    const dia = omron[1] - preset[1];

    return {
      run: text('v43RunLabel') || 'Run terpilih',
      preset,
      omron,
      sys,
      dia,
      inTarget: Math.abs(sys) <= 5 && Math.abs(dia) <= 5
    };
  }

  function signature(d) {
    return JSON.stringify([
      d.run, d.preset, d.omron
    ]);
  }

  function showFacts(d) {
    el('aiPreset').textContent = d.preset.join('/');
    el('aiOmron').textContent = d.omron.join('/');
    el('aiDelta').textContent =
      `${fmt(d.sys)} / ${fmt(d.dia)}`;

    el('aiStatus').textContent = d.inTarget
      ? 'Dalam target evaluasi internal ±5 mmHg · ' + d.run
      : 'Di luar target evaluasi internal ±5 mmHg · ' + d.run;
  }

  function fallback(d) {
    return {
      interpretation: d.inTarget
        ? 'Selisih pada run terpilih berada dalam target evaluasi internal proyek. Hasil ini hanya berlaku untuk pengujian tersebut.'
        : 'Terdapat selisih yang melampaui target evaluasi internal proyek. Run ini memerlukan pemeriksaan lebih lanjut.',

      technical:
        'Satu run belum cukup untuk menentukan konsistensi, akurasi keseluruhan, atau keberulangan hasil perangkat.',

      recommendation:
        'Ulangi pengujian bench pada setiap preset, catat hasil Omron, dan verifikasi pembacaan sensor dengan acuan tekanan independen.'
    };
  }

  function validAI(result) {
    if (!result || typeof result !== 'object') return false;

    const fields = [
      result.interpretation,
      result.technical,
      result.recommendation
    ];

    const forbidden =
      /\b(pasien|uji klinis|manusia|diagnosis|tersertifikasi|sertifikasi|akurat|terkalibrasi|layak digunakan|aman digunakan)\b/i;

    return fields.every(value =>
      typeof value === 'string' &&
      value.trim().length >= 12 &&
      value.trim().length <= 320 &&
      !/\d/.test(value) &&
      !forbidden.test(value)
    );
  }

  function render(result) {
    el('aiInterpretation').textContent =
      result.interpretation;

    el('aiTechnical').textContent =
      result.technical;

    el('aiRecommendation').textContent =
      result.recommendation;

    insights.hidden = false;
  }

  let busy = false;

  btn.addEventListener('click', async () => {
    if (busy) return;

    const d = collect();

    insights.hidden = true;

    if (!d) {
      message.hidden = false;
      message.textContent =
        'Belum ada pasangan preset dan hasil Omron ' +
        'yang dapat dibaca pada run ini.';
      return;
    }

    showFacts(d);
    message.hidden = false;
    message.textContent =
      'Ollama sedang menyiapkan interpretasi run terpilih…';

    busy = true;
    btn.disabled = true;
    btn.textContent = 'Menganalisis…';

    const controller = new AbortController();
    const timer = setTimeout(
      () => controller.abort(), 90000
    );

    const prompt = `
Kamu membantu evaluasi teknis prototipe
simulator NIBP PRESCUE di meja laboratorium.

DATA YANG SUDAH DIHITUNG PROGRAM:
Status selisih pada run terpilih:
${d.inTarget
  ? 'Kedua selisih berada dalam target internal proyek.'
  : 'Ada selisih yang melampaui target internal proyek.'}

Hanya SATU run yang dianalisis.
Konsistensi keseluruhan belum dapat disimpulkan.

Balas dengan JSON valid berisi 3 string:
"interpretation", "technical", "recommendation".

Masing-masing satu atau dua kalimat bahasa Indonesia,
maksimal 35 kata per string.

Interpretation: makna status selisih run ini.
Technical: keterbatasan interpretasi satu run.
Recommendation: langkah evaluasi bench lanjutan.

LARANGAN KERAS:
- Jangan tulis angka atau simbol numerik.
- Jangan menyebut nilai preset/Omron yang tidak diberikan.
- Jangan mengklaim kalibrasi atau akurasi perangkat.
- Jangan sarankan pengujian pada manusia.
- Jangan menyatakan perangkat siap digunakan secara medis.
- Jangan sarankan kontrol pompa atau katup.
- Jangan mengarang hasil pengujian lain.
- Jangan menyertakan Markdown.

Hanya JSON.
`;

    try {
      const response = await fetch(
        'http://127.0.0.1:11434/api/generate',
        {
          method: 'POST',
          signal: controller.signal,
          headers: {
            'Content-Type': 'application/json'
          },
          body: JSON.stringify({
            model: 'llama3.2:3b',
            stream: false,
            format: 'json',
            prompt,
            options: {
              temperature: 0.1,
              num_predict: 250
            }
          })
        }
      );

      if (!response.ok) {
        throw new Error('HTTP ' + response.status);
      }

      const body = await response.json();
      const ai = JSON.parse(body.response || '{}');

      if (signature(d) !== signature(collect() || {})) {
        insights.hidden = true;
        message.textContent =
          'Run berubah selama analisis. Klik ulang ' +
          'agar hasil sesuai dengan run terbaru.';
        return;
      }

      if (validAI(ai)) {
        render(ai);
        message.hidden = true;
      } else {
        render(fallback(d));
        message.hidden = false;
        message.textContent =
          'Respons AI tidak lolos pemeriksaan klaim. ' +
          'Ditampilkan ringkasan lokal yang terverifikasi.';
      }

    } catch (error) {
      render(fallback(d));
      message.hidden = false;
      message.textContent =
        'Ollama tidak memberikan hasil yang dapat dipakai. ' +
        'Ditampilkan ringkasan lokal. ' +
        (error.name === 'AbortError'
          ? 'Batas waktu tercapai.'
          : error.message);

    } finally {
      clearTimeout(timer);
      busy = false;
      btn.disabled = false;
      btn.textContent = '✦ Analisis dengan AI';
    }
  });

  // Reveal saat kartu pertama kali masuk viewport
  if (
    'IntersectionObserver' in window &&
    !matchMedia('(prefers-reduced-motion: reduce)').matches
  ) {
    const observer = new IntersectionObserver(entries => {
      for (const entry of entries) {
        if (entry.isIntersecting) {
          entry.target.classList.add('ai-visible');
          observer.unobserve(entry.target);
        }
      }
    }, { threshold: .08 });

    if (section.getBoundingClientRect().top >
        innerHeight - 20) {
      section.classList.add('ai-enter');
      observer.observe(section);
    }
  }

  const initial = collect();
  if (initial) showFacts(initial);
})();
