(() => {
  const I18N = {
    de: {
      ledPower: "LEDs",
      reboot: "Neustart",
      wifi: "WLAN",
      brightness: "Helligkeit",
      firmware: "Firmware",
      colorsTitle: "Farben & Helligkeit",
      hour: "Stunde",
      minute: "Minute",
      second: "Sekunde",
      minBright: "Min. Helligkeit",
      maxBright: "Max. Helligkeit",
      saveColors: "Farben speichern",
      autoTitle: "Automatik Ein/Aus",
      autoEnable: "Zeitsteuerung aktiv",
      onTime: "Einschalten",
      offTime: "Ausschalten",
      saveAuto: "Automatik speichern",
      deviceTitle: "Gerät",
      wifiTitle: "WLAN",
      deviceName: "Gerätename (AP-SSID / OTA-Benutzer)",
      saveName: "Name speichern",
      wifiPsk: "Passwort (PSK)",
      wifiCountry: "Land (Regulierung)",
      saveWifi: "WLAN speichern",
      timeTitle: "Zeit, NTP & Zeitzone",
      ntpServer: "NTP-Server",
      dstStart: "Sommerzeit Beginn",
      stdStart: "Normalzeit Beginn",
      month: "Monat",
      week: "Woche",
      day: "Tag",
      offset: "UTC-Offset (Min)",
      saveNtp: "NTP & Zeitzone speichern",
      manualTime: "Manuelle Uhrzeit",
      setTime: "Zeit setzen",
      otaTitle: "Firmware-Update (OTA)",
      otaFile: "Firmware-Datei (.bin)",
      otaPass: "OTA-Passwort",
      otaUpload: "Firmware hochladen",
      saved: "Gespeichert",
      error: "Fehler beim Speichern",
      rebooting: "Uhr startet neu...",
      rebootConfirm: "Uhr wirklich neu starten?",
      noTime: "Warte auf Zeitsynchronisation...",
      syncPrefix: "Sync",
      manual: "manuell",
      ago: "vor",
      apOnly: "AP-Modus",
      otaDone: "Update fertig, Neustart...",
      otaOnline: "Neustart abgeschlossen",
      otaAuthFail: "Falsches OTA-Passwort",
      months: ["Januar","Februar","März","April","Mai","Juni","Juli","August","September","Oktober","November","Dezember"],
      weeks: ["Erster","Zweiter","Dritter","Vierter","Letzter"],
      days: ["Sonntag","Montag","Dienstag","Mittwoch","Donnerstag","Freitag","Samstag"],
    },
    en: {
      ledPower: "LEDs",
      reboot: "Reboot",
      wifi: "WiFi",
      brightness: "Brightness",
      firmware: "Firmware",
      colorsTitle: "Colors & Brightness",
      hour: "Hour",
      minute: "Minute",
      second: "Second",
      minBright: "Min Brightness",
      maxBright: "Max Brightness",
      saveColors: "Save Colors",
      autoTitle: "Automatic On/Off",
      autoEnable: "Schedule enabled",
      onTime: "Switch On",
      offTime: "Switch Off",
      saveAuto: "Save Schedule",
      deviceTitle: "Device",
      wifiTitle: "WiFi",
      deviceName: "Device Name (AP SSID / OTA User)",
      saveName: "Save Name",
      wifiPsk: "Password (PSK)",
      wifiCountry: "Country (Regulatory)",
      saveWifi: "Save WiFi",
      timeTitle: "Time, NTP & Timezone",
      ntpServer: "NTP Server",
      dstStart: "Daylight Saving Start",
      stdStart: "Standard Time Start",
      month: "Month",
      week: "Week",
      day: "Day",
      offset: "UTC Offset (min)",
      saveNtp: "Save NTP & Timezone",
      manualTime: "Manual Time",
      setTime: "Set Time",
      otaTitle: "Firmware Update (OTA)",
      otaFile: "Firmware File (.bin)",
      otaPass: "OTA Password",
      otaUpload: "Upload Firmware",
      saved: "Saved",
      error: "Save failed",
      rebooting: "Rebooting clock...",
      rebootConfirm: "Reboot the clock now?",
      noTime: "Waiting for time sync...",
      syncPrefix: "Sync",
      manual: "manual",
      ago: "ago",
      apOnly: "AP Mode",
      otaDone: "Update complete, rebooting...",
      otaOnline: "Reboot complete",
      otaAuthFail: "Invalid OTA password",
      months: ["January","February","March","April","May","June","July","August","September","October","November","December"],
      weeks: ["First","Second","Third","Fourth","Last"],
      days: ["Sunday","Monday","Tuesday","Wednesday","Thursday","Friday","Saturday"],
    },
  };

  let lang = "de";
  let currentName = "Clock";
  let currentColors = { hour: "#ff0000", minute: "#00ff00", second: "#0000ff" };
  let ringDots = [];
  let otaRebootPending = false;
  let otaSeenOffline = false;
  let otaDoneAt = 0;

  const $ = (id) => document.getElementById(id);

  function t(key) {
    return (I18N[lang] && I18N[lang][key]) || key;
  }

  function toast(msg, isErr = false) {
    const el = $("toast");
    el.textContent = msg;
    el.className = "toast show" + (isErr ? " err" : "");
    clearTimeout(toast._timer);
    toast._timer = setTimeout(() => el.classList.remove("show"), 2600);
  }

  function initTheme() {
    const saved = localStorage.getItem("theme");
    const prefersLight = window.matchMedia && window.matchMedia("(prefers-color-scheme: light)").matches;
    const theme = saved || (prefersLight ? "light" : "dark");
    document.documentElement.dataset.theme = theme;
  }

  function toggleTheme() {
    const next = document.documentElement.dataset.theme === "light" ? "dark" : "light";
    document.documentElement.dataset.theme = next;
    localStorage.setItem("theme", next);
  }

  function buildLedRing() {
    const svg = $("ledRing");
    const NS = "http://www.w3.org/2000/svg";
    svg.innerHTML = "";
    ringDots = [];
    const cx = 110, cy = 110, r = 96;
    for (let i = 0; i < 60; i++) {
      const angle = ((i / 60) * 2 * Math.PI) - Math.PI / 2;
      const x = cx + r * Math.cos(angle);
      const y = cy + r * Math.sin(angle);
      const c = document.createElementNS(NS, "circle");
      c.setAttribute("cx", x.toFixed(1));
      c.setAttribute("cy", y.toFixed(1));
      c.setAttribute("r", (i % 15 === 0) ? "4.2" : (i % 5 === 0 ? "3.2" : "2.1"));
      c.setAttribute("fill", "var(--border)");
      svg.appendChild(c);
      ringDots.push(c);
    }
  }

  function updateLedRing(st) {
    if (!ringDots.length) return;
    const hourLed = ((st.hour % 12) * 5 + Math.floor((st.minute + 6) / 12)) % 60;
    const minLed = st.minute % 60;
    const secLed = st.second % 60;
    const syncOk = st.syncFresh !== false;
    for (let i = 0; i < 60; i++) {
      let fill = (i % 15 === 0)
        ? (syncOk ? "rgba(180,190,210,0.45)" : "rgba(239,83,80,0.65)")
        : (i % 5 === 0
          ? (syncOk ? "rgba(180,190,210,0.22)" : "rgba(239,83,80,0.35)")
          : "rgba(140,150,170,0.12)");
      let radius = (i % 15 === 0) ? "4.2" : (i % 5 === 0 ? "3.2" : "2.1");
      if (st.powerOn && st.timeValid) {
        if (i === hourLed || i === minLed || i === secLed) {
          radius = "4.2";
        }
        if (i === hourLed) fill = currentColors.hour;
        else if (i === minLed) fill = currentColors.minute;
        else if (i === secLed) fill = currentColors.second;
      }
      ringDots[i].setAttribute("fill", fill);
      ringDots[i].setAttribute("r", radius);
    }
  }

  function fillSelect(sel, labels, startVal) {
    const prev = sel.value;
    sel.innerHTML = "";
    labels.forEach((lbl, idx) => {
      const opt = document.createElement("option");
      opt.value = String(startVal + idx);
      opt.textContent = lbl;
      sel.appendChild(opt);
    });
    if (prev) sel.value = prev;
  }

  const WIFI_COUNTRIES = [
    ["01", "01 (World Safe)"], ["AT", "AT"], ["AU", "AU"], ["BE", "BE"], ["BG", "BG"],
    ["BR", "BR"], ["CA", "CA"], ["CH", "CH"], ["CN", "CN"], ["CY", "CY"], ["CZ", "CZ"],
    ["DE", "DE"], ["DK", "DK"], ["EE", "EE"], ["ES", "ES"], ["FI", "FI"], ["FR", "FR"],
    ["GB", "GB"], ["GR", "GR"], ["HK", "HK"], ["HR", "HR"], ["HU", "HU"], ["IE", "IE"],
    ["IN", "IN"], ["IS", "IS"], ["IT", "IT"], ["JP", "JP"], ["KR", "KR"], ["LI", "LI"],
    ["LT", "LT"], ["LU", "LU"], ["LV", "LV"], ["MT", "MT"], ["MX", "MX"], ["NL", "NL"],
    ["NO", "NO"], ["NZ", "NZ"], ["PL", "PL"], ["PT", "PT"], ["RO", "RO"], ["SE", "SE"],
    ["SI", "SI"], ["SK", "SK"], ["TW", "TW"], ["US", "US"],
  ];

  function populateCountries() {
    const sel = $("wifiCountry");
    if (!sel || sel.options.length) return;
    WIFI_COUNTRIES.forEach(([code, label]) => {
      const opt = document.createElement("option");
      opt.value = code;
      opt.textContent = label;
      sel.appendChild(opt);
    });
  }

  function applyI18n() {
    document.documentElement.lang = lang;
    $("langBtn").textContent = lang.toUpperCase();
    document.querySelectorAll("[data-i18n]").forEach((el) => {
      el.textContent = t(el.dataset.i18n);
    });
    fillSelect($("dstMonth"), I18N[lang].months, 1);
    fillSelect($("stdMonth"), I18N[lang].months, 1);
    fillSelect($("dstWeek"), I18N[lang].weeks, 1);
    fillSelect($("stdWeek"), I18N[lang].weeks, 1);
    fillSelect($("dstDay"), I18N[lang].days, 0);
    fillSelect($("stdDay"), I18N[lang].days, 0);
  }

  function formatAge(sec) {
    const d = Math.floor(sec / 86400);
    const h = Math.floor((sec % 86400) / 3600);
    const m = Math.floor((sec % 3600) / 60);
    const s = Math.floor(sec % 60);
    const parts = [];
    if (d) parts.push(`${d}d`);
    if (d || h) parts.push(`${h}h`);
    if (d || h || m) parts.push(`${m}m`);
    parts.push(`${s}s`);
    return parts.join(" ");
  }

  async function apiJson(url, method = "GET", payload = null) {
    const opts = { method, headers: {} };
    if (payload !== null) {
      opts.headers["Content-Type"] = "application/json";
      opts.body = JSON.stringify(payload);
    }
    const res = await fetch(url, opts);
    if (!res.ok) throw new Error(`HTTP ${res.status}`);
    return res.json();
  }

  async function refreshStatus() {
    try {
      const st = await apiJson("/api/status");
      currentName = st.name;
      $("deviceTitle").textContent = st.name;
      document.title = st.name;
      $("clockTime").textContent = st.timeValid ? st.timeStr : "--:--:--";
      $("powerToggle").checked = !!st.powerOn;

      const dot = $("statusDot");
      const ntpOk = !!(st.timeValid && st.isNtp && st.syncFresh);
      if (!st.timeValid) {
        dot.className = "dot err";
        dot.title = t("noTime");
      } else if (ntpOk) {
        dot.className = "dot ok";
        dot.title = "NTP OK";
      } else {
        dot.className = "dot warn";
        dot.title = st.isNtp ? "NTP stale" : t("manual");
      }

      if (!st.timeValid) {
        $("syncInfo").textContent = t("noTime");
      } else {
        const src = st.isNtp ? "NTP" : t("manual");
        const age = formatAge(st.lastSyncAgeSec || 0);
        $("syncInfo").textContent = lang === "de"
          ? `${t("syncPrefix")} (${src}) ${t("ago")} ${age}`
          : `${t("syncPrefix")} (${src}) ${age} ${t("ago")}`;
      }

      $("httpsBadge").hidden = !st.https;
      if (st.wifiConnected) {
        const ch = st.wifiChannel || 0;
        const band = ch > 14 ? "5 GHz" : (ch > 0 ? "2.4 GHz" : "");
        const extra = band ? ` · ${band} Ch ${ch}` : "";
        $("metaWifi").textContent = `${st.staIp} (${st.rssi} dBm${extra})`;
      } else {
        $("metaWifi").textContent = `${t("apOnly")} (${st.apIp || "192.168.4.1"})`;
      }
      $("metaBright").textContent = `${Math.round((st.brightness || 0) * 100)}%`;
      $("metaFw").textContent = `${st.target} · ${st.fwVersion}`;

      updateLedRing(st);

      if (otaRebootPending && (otaSeenOffline || (Date.now() - otaDoneAt) > 6000)) {
        otaRebootPending = false;
        otaSeenOffline = false;
        $("otaStatus").textContent = t("otaOnline");
        $("otaProgressWrap").hidden = true;
        $("otaFile").value = "";
        toast(t("otaOnline"));
        loadSettings().catch(() => {});
      }
    } catch (_) {
      $("statusDot").className = "dot";
      if (otaRebootPending) {
        otaSeenOffline = true;
      }
    }
  }

  async function loadSettings() {
    const cfg = await apiJson("/api/settings");
    lang = cfg.lang === "en" ? "en" : "de";
    applyI18n();

    currentName = cfg.name;
    $("deviceName").value = cfg.name || "";
    $("wifiSsid").value = cfg.wifiSsid || "";
    $("wifiPsk").value = "";
    $("wifiCountry").value = cfg.wifiCountry || "01";
    $("ntpServer").value = cfg.ntpServer || "";

    $("autoEnable").checked = !!cfg.autoOnOffEnable;
    $("autoOnTime").value = cfg.autoOnTime || "06:00:00";
    $("autoOffTime").value = cfg.autoOffTime || "00:00:00";

    $("colHour").value = cfg.colHour || "#ff0000";
    $("colMinute").value = cfg.colMinute || "#00ff00";
    $("colSecond").value = cfg.colSecond || "#0000ff";
    currentColors = { hour: $("colHour").value, minute: $("colMinute").value, second: $("colSecond").value };

    const minP = Math.round((cfg.minBrightness ?? 0.1) * 100);
    const maxP = Math.round((cfg.maxBrightness ?? 1.0) * 100);
    $("minBrightness").value = minP;
    $("maxBrightness").value = maxP;
    $("minBrightVal").textContent = `${minP}%`;
    $("maxBrightVal").textContent = `${maxP}%`;

    if (cfg.tzDst) {
      $("dstMonth").value = String(cfg.tzDst.month);
      $("dstWeek").value = String(cfg.tzDst.week);
      $("dstDay").value = String(cfg.tzDst.day);
      $("dstHour").value = String(cfg.tzDst.hour);
      $("dstOffset").value = String(cfg.tzDst.offsetMin);
    }
    if (cfg.tzStd) {
      $("stdMonth").value = String(cfg.tzStd.month);
      $("stdWeek").value = String(cfg.tzStd.week);
      $("stdDay").value = String(cfg.tzStd.day);
      $("stdHour").value = String(cfg.tzStd.hour);
      $("stdOffset").value = String(cfg.tzStd.offsetMin);
    }
  }

  async function savePartial(payload) {
    try {
      await apiJson("/api/settings", "POST", payload);
      toast(t("saved"));
      refreshStatus();
    } catch (_) {
      toast(t("error"), true);
    }
  }

  function bindEvents() {
    $("themeBtn").addEventListener("click", toggleTheme);

    $("langBtn").addEventListener("click", async () => {
      lang = lang === "de" ? "en" : "de";
      applyI18n();
      await savePartial({ lang });
    });

    $("powerToggle").addEventListener("change", async (e) => {
      try {
        await apiJson("/api/power", "POST", { powerOn: e.target.checked });
        refreshStatus();
      } catch (_) {
        toast(t("error"), true);
      }
    });

    $("rebootBtn").addEventListener("click", async () => {
      if (!confirm(t("rebootConfirm"))) return;
      try {
        await apiJson("/api/reboot", "POST", {});
        toast(t("rebooting"));
      } catch (_) {
        toast(t("error"), true);
      }
    });

    $("minBrightness").addEventListener("input", (e) => {
      const v = Number(e.target.value);
      $("minBrightVal").textContent = `${v}%`;
      if (v > Number($("maxBrightness").value)) {
        $("maxBrightness").value = String(v);
        $("maxBrightVal").textContent = `${v}%`;
      }
    });
    $("maxBrightness").addEventListener("input", (e) => {
      const v = Number(e.target.value);
      $("maxBrightVal").textContent = `${v}%`;
      if (v < Number($("minBrightness").value)) {
        $("minBrightness").value = String(v);
        $("minBrightVal").textContent = `${v}%`;
      }
    });

    $("formColors").addEventListener("submit", (e) => {
      e.preventDefault();
      currentColors = { hour: $("colHour").value, minute: $("colMinute").value, second: $("colSecond").value };
      savePartial({
        colHour: currentColors.hour,
        colMinute: currentColors.minute,
        colSecond: currentColors.second,
        minBrightness: Number($("minBrightness").value) / 100,
        maxBrightness: Number($("maxBrightness").value) / 100,
      });
    });

    $("formAuto").addEventListener("submit", (e) => {
      e.preventDefault();
      savePartial({
        autoOnOffEnable: $("autoEnable").checked,
        autoOnTime: $("autoOnTime").value,
        autoOffTime: $("autoOffTime").value,
      });
    });

    $("formName").addEventListener("submit", (e) => {
      e.preventDefault();
      savePartial({ name: $("deviceName").value.trim() });
    });

    $("formWifi").addEventListener("submit", (e) => {
      e.preventDefault();
      const payload = {
        wifiSsid: $("wifiSsid").value.trim(),
        wifiCountry: $("wifiCountry").value,
      };
      if ($("wifiPsk").value.length > 0) payload.wifiPsk = $("wifiPsk").value;
      savePartial(payload);
    });

    $("formNtp").addEventListener("submit", (e) => {
      e.preventDefault();
      savePartial({
        ntpServer: $("ntpServer").value.trim(),
        tzDst: {
          month: Number($("dstMonth").value),
          week: Number($("dstWeek").value),
          day: Number($("dstDay").value),
          hour: Number($("dstHour").value),
          offsetMin: Number($("dstOffset").value),
        },
        tzStd: {
          month: Number($("stdMonth").value),
          week: Number($("stdWeek").value),
          day: Number($("stdDay").value),
          hour: Number($("stdHour").value),
          offsetMin: Number($("stdOffset").value),
        },
      });
    });

    $("formManualTime").addEventListener("submit", async (e) => {
      e.preventDefault();
      try {
        await apiJson("/api/time", "POST", { time: $("manualTime").value });
        toast(t("saved"));
        refreshStatus();
      } catch (_) {
        toast(t("error"), true);
      }
    });

    $("formOta").addEventListener("submit", (e) => {
      e.preventDefault();
      const file = $("otaFile").files[0];
      const pass = $("otaPass").value;
      if (!file) return;

      const wrap = $("otaProgressWrap");
      const bar = $("otaProgressBar");
      const status = $("otaStatus");
      const btn = $("otaBtn");
      wrap.hidden = false;
      bar.style.width = "0%";
      btn.disabled = true;
      status.textContent = "0%";

      const xhr = new XMLHttpRequest();
      xhr.open("POST", "/api/ota", true);
      xhr.setRequestHeader("Authorization", "Basic " + btoa(`${currentName}:${pass}`));
      xhr.setRequestHeader("Content-Type", "application/octet-stream");

      xhr.upload.onprogress = (ev) => {
        if (ev.lengthComputable) {
          const pct = Math.round((ev.loaded / ev.total) * 100);
          bar.style.width = `${pct}%`;
          status.textContent = `${pct}%`;
        }
      };
      xhr.onload = () => {
        btn.disabled = false;
        if (xhr.status === 200) {
          bar.style.width = "100%";
          status.textContent = t("otaDone");
          toast(t("otaDone"));
          otaRebootPending = true;
          otaSeenOffline = false;
          otaDoneAt = Date.now();
        } else if (xhr.status === 401) {
          status.textContent = t("otaAuthFail");
          toast(t("otaAuthFail"), true);
        } else {
          status.textContent = `HTTP ${xhr.status}`;
          toast(t("error"), true);
        }
      };
      xhr.onerror = () => {
        btn.disabled = false;
        status.textContent = t("error");
        toast(t("error"), true);
      };
      xhr.send(file);
    });
  }

  async function boot() {
    initTheme();
    buildLedRing();
    populateCountries();
    applyI18n();
    bindEvents();
    try {
      await loadSettings();
    } catch (_) {}
    await refreshStatus();
    setInterval(refreshStatus, 1000);
  }

  boot();
})();
