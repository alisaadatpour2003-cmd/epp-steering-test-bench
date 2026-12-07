const pages = {
  operator: "آزمون قطعه",
  history: "سوابق و گزارش",
  diagnostics: "پایش و دیاگ",
  recipes: "دستورهای آزمون",
  station: "فیکسچر و کالیبراسیون",
  audit: "رویدادها",
};

const profiles = {
  epp: {
    code: "EPP-BENCH / 01",
    name: "EPP · بنچ عملکرد",
    description: "اندازه‌گیری مستقل گشتاور، بررسی Assist و رفتار ECU با ورودی‌های کنترل‌شده",
    steps: [
      ["شناسایی قطعه", "ثبت QR، لیبل و شناسه‌های ECU", 3],
      ["پیش‌شرط و DTC اولیه", "فیکسچر، تغذیه، IGN و سلامت CAN / SENT", 5],
      ["مرجع صفر و جهت", "تطبیق جهت و صفر زاویه و تورک‌متر", 6],
      ["Assist چپ و راست", "مقایسهٔ گشتاور تورک‌متر با محدودهٔ پروفایل", 15],
      ["وابستگی به سرعت", "تغییر سرعت شبیه‌سازی‌شده و ثبت پاسخ", 8],
      ["DTC نهایی و توقف", "ثبت پاسخ نهایی و تأیید توقف از کنترلر", 5],
      ["اعتبارسنجی و ثبت گزارش", "تطبیق شناسهٔ اجرا و بررسی آرشیو", 4],
    ],
  },
  legacy: {
    code: "EPS-EOL / LEGACY",
    name: "EPS خط تولید · فیکسچر کامل",
    description: "روند پنل قدیمی شامل موقعیت سیبک‌ها، RES، Boost و کورس",
    steps: [
      ["بارکد و تنظیم فیکسچر", "ثبت Gearbox QR و Shortgear Label", 4],
      ["شناسه‌ها و سلامت اولیه", "IGN، باتری، SAS، دما، CAN و DTC اولیه", 5],
      ["صفر و آزمون RES", "بازگشت به صفر و ثبت زاویه، گشتاور و جریان", 7],
      ["Boost · ۵ km/h", "هدایت اپراتور برای حرکت چپ و راست", 10],
      ["Boost · ۸۰ km/h", "تکرار آزمون در سرعت شبیه‌سازی‌شدهٔ دوم", 10],
      ["کورس و تقارن چپ / راست", "اندازه‌گیری با دو خط‌کش و ارزیابی تقارن", 6],
      ["Final Clear و ثبت گزارش", "خواندن وضعیت نهایی و ثبت نتیجهٔ مرحله‌ها", 4],
    ],
  },
  delta: {
    code: "DELTA-IPM / ENG",
    name: "Delta · اعتبارسنجی موقعیت",
    description: "آزمون مهندسی درایو و مسیر ثبت A2، جدا از پذیرش قطعهٔ EPP",
    steps: [
      ["آمادگی ارتباط CANopen", "تطبیق Node، Build و نقشهٔ PDO", 4],
      ["آمادگی ثبت", "بررسی مقصد زنده، کارت و ظرفیت آرشیو", 4],
      ["مرجع زاویه", "ثبت صفر، مقیاس PUU و منبع زمان", 6],
      ["دنبال‌کردن فرمان موقعیت", "مقایسهٔ Target و Actual و تازگی فیدبک", 15],
      ["ارزیابی حرکت و ثبت", "بررسی خطای تعقیب و گسست‌های داده", 8],
      ["توقف و بررسی Statusword", "دریافت وضعیت واقعی درایو و علت پایان", 5],
      ["اعتبارسنجی A2L", "شمار نمونه، CRC، افت ثبت و A2OK", 4],
    ],
  },
};

const scenarios = {
  pass: ["اجرای عادی", "همهٔ مراحل انجام و گزارش ثبت می‌شود."],
  fail: ["رد عملکردی", "گشتاور از حد نمایشی خارج می‌شود. گزارش علت رد را نگه می‌دارد."],
  stale: ["قطع دادهٔ تازه", "فیدبک و ارتباط نامعتبر می‌شوند. آزمون بدون داوری محصول خاتمه می‌یابد."],
  archive: ["آرشیو در انتظار", "آزمون عملکردی کامل می‌شود و آزادسازی قطعه تا تأیید ثبت در انتظار می‌ماند."],
  interlock: ["اینترلاک باز", "باز بودن حفاظ، شروع را مسدود می‌کند."],
};

const statuses = {
  ready: ["آمادهٔ شروع", "ok"],
  running: ["در حال آزمون", "active"],
  pass: ["PASS · قبول", "ok"],
  fail: ["FAIL · رد", "error"],
  aborted: ["ABORTED · متوقف", "warn"],
  invalid: ["INVALID · نامعتبر", "error"],
};

const chartModes = {
  torque: ["گشتاور", "N·m", 6, "تورک‌متر مرجع", "هدف پروفایل"],
  angle: ["زاویه", "°", 120, "زاویهٔ اندازه‌گیری‌شده", "زاویهٔ فرمان"],
  current: ["جریان", "A", 50, "جریان اندازه‌گیری‌شده", "حد نمایشی"],
  stroke: ["کورس", "mm", 90, "خط‌کش راست", "خط‌کش چپ"],
};

const history = [
  { id: "SIM-0041", serial: "DEMO-EPP-041", label: "SG-DEMO-041", profile: "epp", status: "pass", archive: "saved", reason: "تمام معیارهای نمایشی داخل حدود", time: "09:36:08", elapsed: 46, stage: 7 },
  { id: "SIM-0040", serial: "DEMO-EPP-040", label: "SG-DEMO-040", profile: "epp", status: "fail", archive: "saved", reason: "Assist راست خارج از حد نمایشی", time: "09:31:26", elapsed: 28, stage: 3 },
  { id: "SIM-0039", serial: "DEMO-EPP-040", label: "SG-DEMO-040", profile: "epp", status: "aborted", archive: "saved", reason: "درخواست توقف اپراتور", time: "09:26:12", elapsed: 11, stage: 2 },
  { id: "SIM-0038", serial: "DEMO-EPS-038", label: "SG-DEMO-038", profile: "legacy", status: "pass", archive: "saved", reason: "آزمون خط تولید کامل شد", time: "09:20:35", elapsed: 46, stage: 7 },
];

const state = {
  page: "operator",
  role: "operator",
  profile: "epp",
  scenario: "pass",
  status: "running",
  archive: "idle",
  paused: true,
  elapsed: 24,
  stage: 3,
  chart: "torque",
  serial: "DEMO-EPP-042",
  label: "SG-DEMO-042",
  reason: "",
  sequence: 42,
  audit: [
    { time: "09:41:26", level: "active", source: "کنترلر", detail: "ورود به آزمون Assist چپ و راست" },
    { time: "09:41:20", level: "ok", source: "کالیبراسیون", detail: "صفر و جهت با مرجع نمایشی تطبیق یافت" },
    { time: "09:41:12", level: "ok", source: "شناسه", detail: "قطعه و لیبل نمونه ثبت شدند" },
  ],
  acknowledged: false,
  search: "",
  filter: "",
};

const view = document.querySelector("#view");
const dialog = document.querySelector("#dialog");
const byId = (id) => document.getElementById(id);
const badge = (label, kind = "") => `<span class="pill ${kind}">${label}</span>`;
const dot = (kind) => `<span class="dot ${kind}" aria-hidden="true"></span>`;
const bdi = (value) => `<bdi>${value}</bdi>`;
const safe = (value) => String(value).replaceAll("&", "&amp;").replaceAll("<", "&lt;").replaceAll(">", "&gt;").replaceAll('"', "&quot;").replaceAll("'", "&#39;");
const id = () => "SIM-" + String(state.sequence).padStart(4, "0");
const profile = () => profiles[state.profile];
const elapsed = (seconds) => `${String(Math.floor(seconds / 60)).padStart(2, "0")}:${String(seconds % 60).padStart(2, "0")}`;
const running = () => state.status === "running";
const terminal = () => !running() && state.status !== "ready";
const clock = () => new Date().toLocaleTimeString("en-GB", { hour12: false });

function event(source, detail, level = "active") {
  state.audit.unshift({ time: clock(), source, detail, level });
}

function archiveBadge(value) {
  if (value === "saved") return badge("ثبت شد", "ok");
  if (value === "pending") return badge("در انتظار ثبت", "warn");
  return badge("—");
}

function stationStatus() {
  if (state.status === "ready" && state.scenario === "interlock") return ["شروع مسدود · حفاظ باز", "error"];
  if (state.status === "ready" && (!state.serial || !state.label)) return ["در انتظار شناسهٔ قطعه", "warn"];
  return statuses[state.status];
}

function toast(message) {
  const el = byId("toast");
  el.textContent = message;
  el.hidden = false;
  clearTimeout(toast.timeout);
  toast.timeout = setTimeout(() => { el.hidden = true; }, 3200);
}

function openDialog(title, content) {
  dialog.innerHTML = `<div class="dialog-head"><h2>${title}</h2><button type="button" data-action="close">بستن</button></div>${content}`;
  dialog.showModal();
}

function pageHead(title, subtitle, actions = "") {
  return `<div class="page-head"><div><h1>${title}</h1><p>${subtitle}</p></div>${actions}</div>`;
}

function detailList(values) {
  return `<dl class="detail-list">${values.map(([name, value]) => `<div><dt>${name}</dt><dd>${value}</dd></div>`).join("")}</dl>`;
}

function health() {
  const invalid = state.status === "invalid";
  const guarded = state.scenario === "interlock";
  const rows = [
    ["حفاظ و اینترلاک", guarded ? "باز" : "بسته", guarded ? "error" : "ok"],
    ["کنترلر", invalid ? "بدون فیدبک تازه" : "در دسترس", invalid ? "error" : "ok"],
    [state.profile === "delta" ? "CANopen" : "CAN خودرو", invalid ? "Timeout" : "فعال", invalid ? "error" : "ok"],
    [state.profile === "delta" ? "UDP زنده" : "SENT", state.profile === "delta" ? "A2UD" : "۳ کانال نمونه", invalid ? "warn" : "ok"],
    ["ذخیره‌ساز", state.archive === "pending" ? "در انتظار" : "آماده", state.archive === "pending" ? "warn" : "ok"],
  ];
  return `<div class="health">${rows.map(([name, value, kind]) => `<div>${dot(kind)}<strong>${name}</strong><small>${value}</small></div>`).join("")}</div>`;
}

function kpi(label, key, value, unit, origin, status) {
  return `<article class="card kpi"><div class="label">${label}${dot(status)}</div><div class="value"><small>${unit}</small><bdi id="metric-${key}">${value}</bdi></div><div class="origin">${origin}</div></article>`;
}

function valuesAt(t, mode) {
  if (mode === "current") return [9 + 27 * Math.abs(Math.sin(t / 4)), 43];
  if (state.scenario === "fail" && t >= 23 && t <= 25) {
    if (state.profile !== "delta" && mode === "torque") return [1.32, 1.50];
    if (state.profile === "delta" && mode === "angle") return [38.4, 42];
  }
  const scale = chartModes[mode][2];
  const target = Math.sin(t * .27) * scale * .72;
  const measured = Math.sin(t * .27 - .16) * scale * .69 + Math.sin(t * 1.7) * scale * .026;
  return [measured, target];
}

function metrics() {
  const valid = running() || terminal();
  const fresh = state.status !== "invalid";
  const tone = valid ? (fresh ? "active" : "error") : "";
  const source = fresh ? " · نمونهٔ شبیه‌سازی" : " · قدیمی";
  const active = (n) => valid ? n : "—";
  const t = fresh ? state.elapsed : Math.max(0, state.elapsed - 3);
  if (state.profile === "delta") {
    const [actual, target] = valuesAt(t, "angle");
    return [
      ["موقعیت هدف", "target", active(target.toFixed(2)), "°", "فرمان" + source, tone],
      ["موقعیت واقعی", "angle", active(actual.toFixed(2)), "°", "بازخورد درایو" + source, tone],
      ["خطای تعقیب", "tracking", active((target - actual).toFixed(2)), "°", "هدف − واقعی" + source, tone],
      ["Statusword", "word", active("0x0027"), "", "TPDO1 · نمونه", tone],
    ];
  }
  return [
    ["گشتاور شفت", "torque", active(valuesAt(t, "torque")[0].toFixed(2)), "N·m", "تورک‌متر مرجع" + source, tone],
    ["زاویهٔ محور", "angle", active(valuesAt(t, "angle")[0].toFixed(1)), "°", "مرجع مکانیکی" + source, tone],
    ["ولتاژ ورودی EPP", "voltage", active((12.38 + Math.sin(t) * .06).toFixed(2)), "V", "اندازه‌گیری در DUT" + source, tone],
    ["جریان تغذیه", "current", active(valuesAt(t, "current")[0].toFixed(1)), "A", "اندازه‌گیری خارجی" + source, tone],
  ];
}

function operatorPage() {
  const [status, kind] = stationStatus();
  const headline = pageHead("آزمون قطعه", profile().name, badge(status, kind));
  const stepList = profile().steps.map(([name], index) => {
    const completed = index < state.stage;
    const current = index === state.stage && running();
    const failed = index === state.stage && ["fail", "invalid", "aborted"].includes(state.status);
    const label = completed ? "انجام شد" : current ? "در حال اجرا" : failed ? "پایان مرحله" : "در انتظار";
    const style = completed ? "done" : current ? "current" : failed ? "failed" : "";
    return `<li class="step ${style}"><span class="n">${completed ? "✓" : String(index + 1).padStart(2, "0")}</span><strong>${name}</strong><small>${label}</small></li>`;
  }).join("");
  const instruction = state.reason || (state.scenario === "interlock" ? "برای شروع، حفاظ باید بسته و اینترلاک توسط کنترلر تأیید شود." : running() ? profile().steps[state.stage][1] : "قطعه را در فیکسچر قرار بده و شناسه‌ها را ثبت کن.");
  const promptStyle = kind === "error" ? "error" : state.scenario === "interlock" || state.archive === "pending" || state.status === "aborted" ? "warn" : "";
  const modes = state.profile === "delta" ? ["angle"] : state.profile === "legacy" ? ["torque", "angle", "current", "stroke"] : ["torque", "angle", "current"];
  const [, unit, , measure, ref] = chartModes[state.chart];
  return `${headline}${health()}
    <section class="card run-card"><div class="run-meta">
      <div><small>شناسهٔ اجرا</small>${bdi(id())}</div>
      <div><small>شناسهٔ قطعه</small>${bdi(safe(state.serial))}</div>
      <div><small>دستور آزمون</small>${bdi(profile().code)}</div>
      <div><small>زمان سپری‌شده</small><bdi id="run-clock">${elapsed(state.elapsed)}</bdi></div>
    </div><div class="row">${state.archive !== "idle" ? archiveBadge(state.archive) : ""}<button data-action="identify" ${running() ? "disabled" : ""}>شناسه‌ها</button></div></section>
    <section class="kpis" aria-label="اندازه‌گیری‌ها">${metrics().map((item) => kpi(...item)).join("")}</section>
    <div class="operator-grid">
      <section class="card"><div class="card-title"><div><h2>مراحل آزمون</h2><p>${state.stage} از ${profile().steps.length} مرحله انجام شده</p></div></div><ol class="steps">${stepList}</ol><p class="prompt ${promptStyle}">${instruction}</p></section>
      <div class="stack">
        <section class="card"><div class="card-title"><div><h2>روند اندازه‌گیری</h2><p>زمان اجرای آزمون · ${unit}</p></div><div class="segmented" aria-label="نوع نمودار">${modes.map((m) => `<button data-action="chart" data-value="${m}" aria-pressed="${m === state.chart}" class="${m === state.chart ? "selected" : ""}">${chartModes[m][0]}</button>`).join("")}</div></div>
        <canvas id="chart" class="chart" role="img" aria-label="نمودار نمایشی ${chartModes[state.chart][0]} بر حسب زمان"></canvas>
        <div class="legend"><span><i class="line-key"></i> ${measure}</span><span><i class="line-key ref"></i> ${ref}</span><span>${state.status === "invalid" ? "آخرین دادهٔ معتبر؛ ادامه بدون داده" : "دادهٔ شبیه‌سازی‌شده"}</span></div></section>
        <section class="card"><div class="card-title"><h2>شواهد اجرا</h2><button data-action="diagnostics">جزئیات دیاگ</button></div>
        <div class="data-list"><div><small>${state.profile === "delta" ? "فیدبک درایو" : "DTC اولیه"}</small>${badge(state.status === "ready" ? "در انتظار" : state.profile === "delta" ? "تازه · دمو" : "بدون خطا · دمو", state.status === "ready" ? "" : "ok")}</div><div><small>نتیجهٔ آزمون</small>${badge(status, kind)}</div><div><small>آرشیو اجرا</small>${archiveBadge(state.archive)}</div></div></section>
      </div>
    </div>`;
}

function drawChart() {
  const canvas = byId("chart");
  if (!canvas) return;
  const dpr = devicePixelRatio || 1;
  const w = canvas.clientWidth;
  const h = canvas.clientHeight;
  if (!w || !h) return;
  canvas.width = Math.round(w * dpr);
  canvas.height = Math.round(h * dpr);
  const ctx = canvas.getContext("2d");
  ctx.scale(dpr, dpr);
  const [, unit, max] = chartModes[state.chart];
  const min = state.chart === "current" ? 0 : -max;
  const left = 51, right = w - 16, top = 25, bottom = h - 31;
  const duration = Math.max(24, state.elapsed);
  const x = (t) => left + (right - left) * t / duration;
  const y = (v) => bottom - (bottom - top) * (v - min) / (max - min);
  ctx.fillStyle = "#a8bac8";
  ctx.font = "11px Consolas, monospace";
  ctx.fillText(unit, 9, 16);
  for (let i = 0; i <= 4; i++) {
    const v = min + (max - min) * i / 4;
    ctx.strokeStyle = i === 2 ? "#415461" : "#2c3d49";
    ctx.beginPath(); ctx.moveTo(left, y(v)); ctx.lineTo(right, y(v)); ctx.stroke();
    ctx.textAlign = "right"; ctx.fillText(String(v), left - 8, y(v) + 4);
  }
  for (let i = 0; i <= 4; i++) {
    const t = duration * i / 4;
    ctx.strokeStyle = "#263743";
    ctx.beginPath(); ctx.moveTo(x(t), top); ctx.lineTo(x(t), bottom); ctx.stroke();
    ctx.textAlign = "center"; ctx.fillText(Math.round(t) + "s", x(t), bottom + 18);
  }
  if (state.elapsed === 0) return;
  const end = state.status === "invalid" ? Math.max(0, state.elapsed - 3) : state.elapsed;
  for (const series of [1, 0]) {
    ctx.strokeStyle = series ? "#9baabd" : "#5bd9c6";
    ctx.lineWidth = series ? 1.5 : 2.4;
    ctx.setLineDash(series ? [6, 5] : []);
    ctx.beginPath();
    for (let i = 0; i <= 160; i++) {
      const t = i / 160 * end;
      const value = valuesAt(t, state.chart)[series];
      if (i === 0) ctx.moveTo(x(t), y(value));
      else ctx.lineTo(x(t), y(value));
    }
    ctx.stroke();
  }
}

function historyRows() {
  const q = state.search.toLowerCase();
  const visible = history.filter((run) => (!state.filter || run.status === state.filter) &&
    [run.serial, run.id, run.label].some((key) => key.toLowerCase().includes(q)));
  return visible.length ? visible.map((run) => `<tr><td>${bdi(run.id)}</td><td>${bdi(safe(run.serial))}</td><td>${profiles[run.profile].name}</td><td>${badge(...statuses[run.status])}</td><td>${archiveBadge(run.archive)}</td><td>${safe(run.reason)}</td><td><button data-action="report" data-value="${run.id}">باز کردن</button></td></tr>`).join("") : '<tr><td colspan="7">اجرایی با این فیلتر پیدا نشد.</td></tr>';
}

function historyPage() {
  return `${pageHead("سوابق و گزارش", "ردیابی قطعه با شناسهٔ اجرا، نسخهٔ دستور آزمون و شواهد هر مرحله", '<button data-action="csv">دانلود خلاصهٔ CSV</button>')}
    <section class="card"><div class="filters"><input id="history-search" aria-label="جست‌وجوی شناسه" placeholder="جست‌وجوی سریال، لیبل یا شناسهٔ اجرا" value="${safe(state.search)}"><select id="history-filter" aria-label="فیلتر نتیجه"><option value="">همهٔ نتایج</option>${["pass", "fail", "aborted", "invalid"].map((s) => `<option value="${s}" ${s === state.filter ? "selected" : ""}>${statuses[s][0]}</option>`).join("")}</select></div>
    <div class="table-wrap"><table><thead><tr><th>اجرا</th><th>قطعه</th><th>پروفایل</th><th>نتیجه</th><th>آرشیو</th><th>علت / توضیح</th><th>جزئیات</th></tr></thead><tbody id="history-rows">${historyRows()}</tbody></table></div></section>
    <p class="muted">اجراهای دمو در همین صفحه نگه‌داری می‌شوند. خروجی CSV برای باز کردن در Excel است.</p>`;
}

function diagnosticsPage() {
  const delta = state.profile === "delta";
  const invalid = state.status === "invalid";
  const fault = state.status === "fail";
  const signalRows = delta ? [
    ["TPDO1", "موقعیت واقعی، Statusword، Error code", "0x181 · دمو"],
    ["RPDO1", "موقعیت هدف و Controlword", "0x201 · دمو"],
    ["A2UD", "CRC بسته، sequence و تازگی نمونه", invalid ? "Timeout · دمو" : "معتبر · دمو"],
    ["A2L / A2OK", "سلامت فایل و تأیید ذخیره روی میزبان", state.archive === "saved" ? "تأیید شد · دمو" : "در انتظار"],
  ] : [
    ["CAN", "زاویهٔ SAS و پیام سرعت", invalid ? "Timeout · دمو" : "تازه · دمو"],
    ["UDS", "شناسه‌ها، DTC، دما و جریان ECU", "پاسخ نمونه"],
    ["SENT 1 / 2", "دو مسیر حسگر، دادهٔ خام و کیفیت", "تطبیق فیزیکی لازم است"],
    ["SENT 3", "مسیر زاویه، زمان و کیفیت", "کالیبراسیون لازم است"],
    ["ADC / RS485", "تورک‌متر، ولتاژ و جریان مستقل", "ورودی پیشنهادی"],
  ];
  return `${pageHead("پایش و دیاگ", "سلامت کانال‌ها، کیفیت داده و شواهد خطا به تفکیک منبع")}${health()}
    <div class="subgrid"><section class="card"><div class="card-title"><h2>منابع داده</h2></div><div class="table-wrap"><table><thead><tr><th>مسیر</th><th>داده</th><th>وضعیت نمونه</th></tr></thead><tbody>${signalRows.map(([bus, value, status]) => `<tr><td>${bdi(bus)}</td><td>${value}</td><td>${status}</td></tr>`).join("")}</tbody></table></div></section>
    <section class="card"><div class="card-title"><h2>${delta ? "درایو و ثبت A2" : "DTC و خطای اجرای آزمون"}</h2></div>
    ${detailList([["قبل از تحریک", "بدون خطای فعال · دمو"], ["وضعیت فعلی", invalid ? badge("فیدبک منقضی", "error") : fault ? badge("خارج از حد نمایشی", "error") : badge("بدون هشدار · دمو", "ok")], ["اقدام پیشنهادی", invalid ? "اتصال و زمان آخرین نمونه را بررسی کن" : fault ? "شاهد مرحله و مقدار اندازه‌گیری را بررسی کن" : "پایش وضعیت"], ["آرشیو", archiveBadge(state.archive)]])}
    ${invalid || fault ? `<div class="dialog-actions"><button data-action="ack" ${state.acknowledged ? "disabled" : ""}>${state.acknowledged ? "مشاهده ثبت شد" : "ثبت مشاهدهٔ هشدار"}</button></div>` : ""}</section></div>
    <section class="card"><div class="card-title"><h2>زمینهٔ تشخیص</h2></div><p class="muted">در پیاده‌سازی، هر رخداد با زمان کنترلر، شناسهٔ اجرا، سن نمونه و ارجاع به دادهٔ خام باز شود. تأیید مشاهده، خطا را پاک نمی‌کند.</p></section>`;
}

function recipesPage() {
  return `${pageHead("دستورهای آزمون", "ترتیب مراحل و حدود پذیرش به نسخهٔ دستور وابسته‌اند")}
    <div class="stack">${Object.entries(profiles).map(([key, p]) => `<section class="card"><div class="card-title"><div><h2>${p.name}</h2><p>${p.description}</p></div><div class="row">${bdi(p.code)}${key === state.profile ? badge("پروفایل فعال", "active") : `<button data-action="profile" data-value="${key}" ${running() ? "disabled" : ""}>انتخاب برای دمو</button>`}<button data-action="recipe-detail" data-value="${key}">مراحل و حدود</button></div></div></section>`).join("")}</div>`;
}

function stationPage() {
  const authorized = state.role === "engineering" && !running();
  return `${pageHead("فیکسچر و کالیبراسیون", "آمادگی مکانیکی و اعتبار ابزار اندازه‌گیری برای شروع آزمون")}${health()}
    <div class="subgrid"><section class="card"><div class="card-title"><h2>آمادگی فیکسچر</h2></div>${detailList([["حفاظ", state.scenario === "interlock" ? badge("باز · دمو", "error") : badge("بسته · دمو", "ok")], ["فیکسچر", state.profile === "legacy" ? "جعبه‌فرمان کامل / خط‌کش چپ و راست" : "پاورپک / سروو / تورک‌متر"], ["توقف اضطراری", "بازخورد سخت‌افزاری در نسخهٔ عملیاتی"], ["شناسهٔ فیکسچر", bdi("FIX-DEMO-01")]])}</section>
    <section class="card"><div class="card-title"><h2>ابزارهای اندازه‌گیری</h2></div>${detailList([["تورک‌متر مرجع", "صفر / جهت / گواهی کالیبراسیون"], ["محور زاویه", "مبدأ / مقیاس / جهت"], ["اندازه‌گیری تغذیه", "ولتاژ DUT / جریان تغذیه"], ["خط‌کش‌ها", state.profile === "legacy" ? "صفر مستقل و اعتبار هر دو کانال" : "وابسته به فیکسچر"]])}
    <div class="dialog-actions"><button data-action="calibration" ${authorized ? "" : "disabled"}>ثبت بررسی مرجع · دمو</button></div><p class="muted">برای این نمونه، نمای مهندسی و توقف آزمون لازم است.</p></section></div>`;
}

function auditPage() {
  return `${pageHead("رویدادها", "روند تصمیم‌ها و تغییر وضعیت از شروع تا ثبت گزارش")}
    <section class="card"><div class="card-title"><h2>ثبت جلسهٔ دمو</h2><span class="muted">${state.audit.length} رخداد</span></div>${state.audit.map((entry) => `<div class="audit-row">${bdi(entry.time)}<span>${dot(entry.level)} ${entry.source}</span><span>${safe(entry.detail)}</span></div>`).join("")}</section>`;
}

const renderPage = { operator: operatorPage, history: historyPage, diagnostics: diagnosticsPage, recipes: recipesPage, station: stationPage, audit: auditPage };

function render() {
  byId("breadcrumb").textContent = pages[state.page];
  document.querySelectorAll("nav [data-page]").forEach((button) => {
    const selected = button.dataset.page === state.page;
    button.classList.toggle("selected", selected);
    if (selected) button.setAttribute("aria-current", "page");
    else button.removeAttribute("aria-current");
  });
  view.innerHTML = renderPage[state.page]();
  const start = byId("start");
  start.textContent = running() ? (state.paused ? "▷ ادامهٔ شبیه‌سازی" : "آزمون در حال اجرا") : terminal() ? "اجرای بعدی" : "▷ شروع آزمون";
  const [status, kind] = stationStatus();
  start.disabled = (running() && !state.paused) || (state.status === "ready" && kind !== "ok");
  byId("stop").disabled = !running();
  byId("footer-status").textContent = state.paused && running() ? "نمای نمونه · زمان متوقف است" : status;
  byId("footer-dot").className = "dot " + kind;
  drawChart();
}

function go(page) {
  state.page = page;
  render();
  window.scrollTo(0, 0);
}

function prepare() {
  state.status = "ready";
  state.elapsed = 0;
  state.stage = 0;
  state.archive = "idle";
  state.reason = "";
  state.paused = false;
  state.acknowledged = false;
}

function nextUnit() {
  state.sequence++;
  state.serial = "";
  state.label = "";
  prepare();
  go("operator");
  identify();
}

function finish(status, reason, archive = "saved") {
  state.status = status;
  state.paused = false;
  state.reason = reason;
  state.archive = archive;
  history.unshift({
    id: id(), serial: state.serial, label: state.label, profile: state.profile, status, archive, reason,
    time: clock(), elapsed: state.elapsed, stage: state.stage,
  });
  event("آزمون", reason, statuses[status][1]);
  event("آرشیو", archive === "saved" ? "گزارش نمونه در سابقه ثبت شد" : "آرشیو در انتظار تأیید ثبت است", archive === "saved" ? "ok" : "warn");
  render();
}

function tick() {
  if (!running() || state.paused) return;
  state.elapsed++;
  if (state.scenario === "fail" && state.elapsed === 25) {
    const reason = state.profile === "delta" ? "خطای تعقیب ۳٫۶° در برابر سقف نمایشی ۲°" :
      "گشتاور مرحلهٔ " + profile().steps[state.stage][0] + " · ۱٫۳۲ در برابر حد نمایشی ۱٫۵۰ N·m";
    finish("fail", reason);
    return;
  }
  if (state.scenario === "stale" && state.elapsed === 22) {
    finish("invalid", "تازگی فیدبک تأیید نشد · پایان بدون داوری قطعه");
    return;
  }
  let boundary = 0;
  const next = profile().steps.findIndex(([, , seconds]) => {
    boundary += seconds;
    return state.elapsed < boundary;
  });
  if (next < 0) {
    state.stage = profile().steps.length;
    const pending = state.scenario === "archive";
    finish("pass", pending ? "عملکرد قبول · آزادسازی در انتظار آرشیو" : "همهٔ مراحل نمایشی قبول و گزارش ثبت شد", pending ? "pending" : "saved");
    return;
  }
  if (next !== state.stage) {
    state.stage = next;
    event("کنترلر", "ورود به مرحلهٔ " + profile().steps[next][0]);
    if (state.page === "operator" || state.page === "audit") render();
    return;
  }
  if (byId("run-clock")) {
    byId("run-clock").textContent = elapsed(state.elapsed);
    for (const [, key, value] of metrics()) byId("metric-" + key).textContent = value;
    drawChart();
  }
}

function identify() {
  openDialog("ثبت شناسه‌های قطعه", `<form id="identity-form" class="form"><label>QR یا سریال قطعه<input name="serial" autofocus required pattern="[A-Za-z0-9][A-Za-z0-9_./\\-]{2,39}" value="${safe(state.serial)}" dir="ltr" maxlength="40"></label><label>لیبل مجموعه<input name="label" required pattern="[A-Za-z0-9][A-Za-z0-9_./\\-]{2,39}" value="${safe(state.label)}" dir="ltr" maxlength="40"></label><p class="muted">برای دمو می‌توانی از DEMO-EPP-043 و SG-DEMO-043 استفاده کنی.</p><div class="dialog-actions"><button class="primary button" type="submit">ثبت شناسه</button></div></form>`);
  byId("identity-form").addEventListener("submit", (e) => {
    e.preventDefault();
    const data = new FormData(e.currentTarget);
    state.serial = data.get("serial").trim();
    state.label = data.get("label").trim();
    event("شناسه", "ثبت شناسهٔ قطعه " + state.serial);
    dialog.close();
    render();
  });
}

function demo() {
  openDialog("سناریوی شبیه‌سازی", `<form id="demo-form" class="form"><label>پروفایل<select name="profile">${Object.entries(profiles).map(([key, p]) => `<option value="${key}" ${key === state.profile ? "selected" : ""}>${p.name}</option>`).join("")}</select></label><label>رفتار نمونه<select name="scenario">${Object.entries(scenarios).map(([key, [name]]) => `<option value="${key}" ${key === state.scenario ? "selected" : ""}>${name}</option>`).join("")}</select></label><p id="scenario-desc" class="notice">${scenarios[state.scenario][1]}</p><div class="dialog-actions"><button class="primary button" type="submit">آماده‌سازی دمو</button></div></form>`);
  const form = byId("demo-form");
  form.elements.scenario.addEventListener("change", () => { byId("scenario-desc").textContent = scenarios[form.elements.scenario.value][1]; });
  form.addEventListener("submit", (e) => {
    e.preventDefault();
    if (running()) finish("aborted", "خروج از اجرای نمونه برای تغییر سناریو");
    state.sequence++;
    state.profile = form.elements.profile.value;
    state.scenario = form.elements.scenario.value;
    state.chart = state.profile === "delta" ? "angle" : "torque";
    state.serial = "DEMO-" + state.profile.toUpperCase() + "-" + state.sequence;
    state.label = "SG-DEMO-" + state.sequence;
    prepare();
    event("دمو", "آماده‌سازی سناریوی " + scenarios[state.scenario][0]);
    dialog.close();
    go("operator");
  });
}

function showReport(run) {
  if (!run) return;
  const steps = profiles[run.profile].steps.map(([name], index) => `<tr><td>${name}</td><td>${index < run.stage ? "انجام شد" : index === run.stage ? "مرحلهٔ پایان" : "اجرا نشد"}</td></tr>`).join("");
  openDialog("پروندهٔ اجرا", `${detailList([["اجرا / قطعه", bdi(run.id + " / " + safe(run.serial))], ["لیبل", bdi(safe(run.label))], ["دستور آزمون", bdi(profiles[run.profile].code)], ["زمان / مدت", bdi(run.time + " / " + elapsed(run.elapsed))], ["نتیجه", badge(...statuses[run.status])], ["آرشیو", archiveBadge(run.archive)], ["شرح", safe(run.reason)]])}
    ${run.archive === "pending" ? `<div class="dialog-actions"><button data-action="archive-confirm" data-value="${run.id}" ${state.role === "quality" ? "" : "disabled"}>شبیه‌سازی تأیید دریافت · نمای کیفیت</button></div>` : ""}
    <div class="table-wrap"><table><thead><tr><th>مرحله</th><th>وضعیت</th></tr></thead><tbody>${steps}</tbody></table></div>`);
}

function exportCsv() {
  const quote = (s) => '"' + String(s).replaceAll('"', '""') + '"';
  const rows = [["Run ID", "Serial", "Label", "Recipe", "Result", "Archive", "Time", "Duration (s)", "Reason"], ...history.map((r) => [r.id, r.serial, r.label, profiles[r.profile].code, r.status, r.archive, r.time, r.elapsed, r.reason])];
  const blob = new Blob(["\uFEFF", rows.map((row) => row.map(quote).join(",")).join("\r\n")], { type: "text/csv;charset=utf-8" });
  const link = document.createElement("a");
  link.href = URL.createObjectURL(blob);
  link.download = "EPP_demo_runs.csv";
  link.click();
  setTimeout(() => URL.revokeObjectURL(link.href), 1000);
  toast("خلاصهٔ همهٔ اجراهای دمو صادر شد.");
}

const actions = {
  close: () => dialog.close(),
  identify,
  chart: (mode) => { state.chart = mode; render(); },
  diagnostics: () => go("diagnostics"),
  csv: exportCsv,
  report: (runId) => showReport(history.find((run) => run.id === runId)),
  "archive-confirm": (runId) => {
    const run = history.find((item) => item.id === runId);
    if (state.role !== "quality" || !run || run.archive !== "pending") return;
    run.archive = "saved";
    run.reason = "عملکرد قبول · تأیید دریافت آرشیو در دمو";
    if (id() === runId) {
      state.archive = run.archive;
      state.reason = run.reason;
    }
    event("آرشیو", "تأیید دریافت نمایشی برای " + runId, "ok");
    dialog.close();
    render();
    showReport(run);
  },
  profile: (key) => {
    if (running()) return;
    if (terminal()) state.sequence++;
    state.profile = key;
    state.chart = key === "delta" ? "angle" : "torque";
    prepare();
    event("دستور آزمون", "انتخاب " + profile().code);
    go("operator");
  },
  "recipe-detail": (key) => {
    const p = profiles[key];
    openDialog(p.name, `<p class="notice">این دستور نمایشی است. حدود واقعی با نسخهٔ ECU، فیکسچر و معیار تأییدشده بارگذاری می‌شوند.</p><div class="table-wrap"><table><thead><tr><th>مرحله</th><th>شاهد لازم</th></tr></thead><tbody>${p.steps.map(([name, requirement]) => `<tr><td>${name}</td><td>${requirement}</td></tr>`).join("")}</tbody></table></div>`);
  },
  ack: () => {
    state.acknowledged = true;
    event("هشدار", "مشاهدهٔ هشدار توسط کاربر دمو ثبت شد", "warn");
    render();
    toast("مشاهدهٔ هشدار در رویدادها ثبت شد.");
  },
  calibration: () => {
    if (state.role !== "engineering" || running()) return;
    event("کالیبراسیون", "بررسی نمایشی مرجع ابزار ثبت شد", "ok");
    toast("بررسی نمایشی مرجع ثبت شد.");
  },
};

document.addEventListener("click", (e) => {
  const button = e.target.closest("button");
  if (!button || button.disabled) return;
  if (button.dataset.page) go(button.dataset.page);
  const action = actions[button.dataset.action];
  if (action) action(button.dataset.value);
});

view.addEventListener("input", (e) => {
  if (e.target.id === "history-search") state.search = e.target.value;
  else if (e.target.id === "history-filter") state.filter = e.target.value;
  else return;
  byId("history-rows").innerHTML = historyRows();
});

byId("role").addEventListener("change", (e) => {
  state.role = e.target.value;
  event("نمای نقش", e.target.selectedOptions[0].textContent);
  render();
});
byId("demo-button").addEventListener("click", demo);
byId("stop").addEventListener("click", () => {
  if (running()) finish("aborted", "توقف نرم‌افزاری نمونه به درخواست اپراتور");
});
byId("start").addEventListener("click", () => {
  if (terminal()) { nextUnit(); return; }
  if (running()) {
    state.paused = false;
  } else {
    state.status = "running";
    event("آزمون", "شروع اجرای " + id(), "ok");
  }
  go("operator");
});
window.addEventListener("resize", drawChart);
setInterval(tick, 450);
render();
