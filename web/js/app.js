(() => {
  "use strict";

  const REPO_API = "https://api.github.com/repos/HctrRB/egg-of-time-vita/releases/latest";
  const RELEASES_URL = "https://github.com/HctrRB/egg-of-time-vita/releases";
  const BUILD_GUIDE_URL = "https://github.com/HctrRB/egg-of-time-vita/blob/main/docs/VITA.md";

  let currentLang = "es";
  let lastReleaseInfo = null;
  let lastTrimBlobUrl = null;

  function detectLang() {
    try {
      const saved = localStorage.getItem("egg_vita_lang");
      if (saved === "es" || saved === "en") return saved;
    } catch (_) {}
    const nav = (navigator.language || "es").toLowerCase();
    return nav.startsWith("es") ? "es" : "en";
  }

  function t(key) {
    const dict = (window.EGG_I18N && window.EGG_I18N[currentLang]) || {};
    return dict[key] || key;
  }

  function formatBytes(bytes) {
    if (bytes >= 1024 * 1024) return `${(bytes / (1024 * 1024)).toFixed(2)} MiB`;
    if (bytes >= 1024) return `${(bytes / 1024).toFixed(1)} KiB`;
    return `${bytes} B`;
  }

  function applyLanguage(lang) {
    currentLang = lang === "en" ? "en" : "es";
    document.documentElement.lang = currentLang;
    try {
      localStorage.setItem("egg_vita_lang", currentLang);
    } catch (_) {}

    document.querySelectorAll("[data-i18n]").forEach((el) => {
      const key = el.getAttribute("data-i18n");
      const dict = (window.EGG_I18N && window.EGG_I18N[currentLang]) || {};
      if (key && Object.prototype.hasOwnProperty.call(dict, key)) {
        el.textContent = dict[key];
      }
    });

    document.querySelectorAll(".lang-btn").forEach((btn) => {
      btn.classList.toggle("active", btn.getAttribute("data-lang") === currentLang);
    });

    renderReleaseBox();
  }

  function parseReleasePayload(data) {
    if (!data || !data.tag_name) return { asset: null, tag: null, htmlUrl: RELEASES_URL };
    const assets = Array.isArray(data.assets) ? data.assets : [];
    const builderAsset =
      assets.find((a) => /builder.*win64\.zip$/i.test(a.name)) ||
      assets.find((a) => /builder.*\.(zip|7z|tar\.gz)$/i.test(a.name)) ||
      assets.find((a) => /\.zip$/i.test(a.name)) ||
      null;
    return {
      tag: data.tag_name,
      name: data.name || data.tag_name,
      publishedAt: data.published_at || null,
      htmlUrl: data.html_url || RELEASES_URL,
      asset: builderAsset
    };
  }

  function renderReleaseBox() {
    const statusEl = document.getElementById("release-status");
    const primaryBtn = document.getElementById("download-builder-btn");
    if (!statusEl || !primaryBtn) return;

    if (!lastReleaseInfo) {
      statusEl.textContent = t("dl_checking");
      primaryBtn.href = RELEASES_URL;
      primaryBtn.textContent = t("dl_fallback_btn");
      return;
    }

    if (lastReleaseInfo.asset) {
      const { tag, asset, htmlUrl } = lastReleaseInfo;
      primaryBtn.href = asset.browser_download_url;
      primaryBtn.textContent = `${t("dl_ready_btn")} (${tag})`;
      statusEl.innerHTML =
        currentLang === "es"
          ? `Versión <a href="${htmlUrl}" target="_blank" rel="noopener"><strong>${tag}</strong></a> · <code>${asset.name}</code> (${formatBytes(asset.size)})`
          : `Version <a href="${htmlUrl}" target="_blank" rel="noopener"><strong>${tag}</strong></a> · <code>${asset.name}</code> (${formatBytes(asset.size)})`;
    } else if (lastReleaseInfo.tag) {
      primaryBtn.href = lastReleaseInfo.htmlUrl || RELEASES_URL;
      primaryBtn.textContent = `${t("dl_fallback_btn")} (${lastReleaseInfo.tag})`;
      statusEl.innerHTML =
        currentLang === "es"
          ? `Versión <strong>${lastReleaseInfo.tag}</strong> · ${t("dl_none_yet")}`
          : `Version <strong>${lastReleaseInfo.tag}</strong> · ${t("dl_none_yet")}`;
    } else {
      primaryBtn.href = lastReleaseInfo.htmlUrl || RELEASES_URL;
      primaryBtn.textContent = t("dl_fallback_btn");
      statusEl.textContent = t("dl_none_yet");
    }
  }

  let checkingRelease = false;
  let lastCheck = 0;

  async function fetchLatestRelease() {
    if (checkingRelease || document.hidden || Date.now() - lastCheck < 60000) return;
    checkingRelease = true;
    lastCheck = Date.now();
    try {
      // Only GitHub decides which stable release is latest, even after a rollback.
      for (const url of [REPO_API, "release.json"]) {
        try {
          const res = await fetch(url, { cache: "no-store", signal: window.AbortSignal?.timeout?.(10000) });
          if (!res.ok) continue;
          const data = await res.json();
          if (!data.tag_name || data.draft || data.prerelease) continue;
          const info = parseReleasePayload(data);
          // A cached Pages response must not roll back a live result during an outage.
          if (url !== REPO_API && lastReleaseInfo?.tag &&
              (info.tag === lastReleaseInfo.tag ? lastReleaseInfo.asset :
                !(Date.parse(info.publishedAt) > Date.parse(lastReleaseInfo.publishedAt)))) return;
          lastReleaseInfo = info;
          renderReleaseBox();
          return;
        } catch (_) {}
      }
      if (!lastReleaseInfo?.tag) {
        lastReleaseInfo = parseReleasePayload(window.EGG_RELEASE_FALLBACK);
        renderReleaseBox();
      }
    } finally {
      checkingRelease = false;
    }
  }

  function wireDropzone(zoneId, inputId, handler) {
    const zone = document.getElementById(zoneId);
    const input = document.getElementById(inputId);
    if (!zone || !input) return;

    const handleFiles = (files) => {
      if (files && files.length > 0) handler(files[0]);
    };

    input.addEventListener("change", () => {
      handleFiles(input.files);
      input.value = "";
    });

    ["dragenter", "dragover"].forEach((ev) => {
      zone.addEventListener(ev, (e) => {
        e.preventDefault();
        zone.classList.add("drag-over");
      });
    });

    ["dragleave", "drop"].forEach((ev) => {
      zone.addEventListener(ev, (e) => {
        e.preventDefault();
        zone.classList.remove("drag-over");
      });
    });

    zone.addEventListener("drop", (e) => {
      handleFiles(e.dataTransfer && e.dataTransfer.files);
    });
  }

  async function handleRomFile(file) {
    const out = document.getElementById("rom-output");
    if (!out) return;
    out.className = "tool-output visible";
    out.textContent =
      currentLang === "es"
        ? `Calculando SHA-1 localmente para ${file.name} (${formatBytes(file.size)})...`
        : `Computing SHA-1 locally for ${file.name} (${formatBytes(file.size)})...`;

    try {
      const info = await window.EggRomCheck.inspectRomFile(file);
      if (info.match) {
        out.className = "tool-output visible ok";
        const note = currentLang === "es" ? info.match.vitaNoteEs : info.match.vitaNoteEn;
        out.innerHTML = `
          <strong>${currentLang === "es" ? "ROM verificada correctamente" : "Verified ROM match"}: ${info.match.region} (${info.match.code})</strong>
          <ul class="kv-list">
            <li>${note}</li>
            <li>${currentLang === "es" ? "Idiomas incluidos" : "Built-in languages"}: <code>${info.match.languages}</code></li>
            <li>${currentLang === "es" ? "Tamaño" : "Size"}: <code>${info.size.toLocaleString()} B</code> (${formatBytes(info.size)})</li>
            <li>SHA-1: <code>${info.sha1}</code></li>
          </ul>`;
      } else {
        out.className = "tool-output visible warn";
        out.innerHTML = `
          <strong>${currentLang === "es" ? "SHA-1 no coincide con ninguna ROM soportada" : "SHA-1 does not match a supported dump"}</strong>
          <ul class="kv-list">
            <li>${currentLang === "es" ? "Cabecera DS" : "DS Header"}: <code>${info.title || "?"}</code> / <code>${info.gameCode || "?"}</code></li>
            <li>${currentLang === "es" ? "Tamaño" : "Size"}: <code>${info.size.toLocaleString()} B</code> (${formatBytes(info.size)})</li>
            <li>SHA-1: <code>${info.sha1}</code></li>
            <li>${
              currentLang === "es"
                ? "Se requiere una copia limpia sin parchear de Chrono Trigger DS (Europa YQUP, USA YQUE o Japón YQUJ)."
                : "An unmodified Chrono Trigger DS dump is required (Europe YQUP, USA YQUE, or Japan YQUJ)."
            }</li>
          </ul>`;
      }
    } catch (err) {
      out.className = "tool-output visible err";
      out.textContent = err && err.message ? err.message : String(err);
    }
  }

  async function handleSteamFile(file) {
    const out = document.getElementById("steam-output");
    if (!out) return;
    out.className = "tool-output visible";
    out.innerHTML = `
      <div>${
        currentLang === "es"
          ? `Procesando <code>${file.name}</code> (${formatBytes(file.size)}) localmente...`
          : `Processing <code>${file.name}</code> (${formatBytes(file.size)}) locally...`
      }</div>
      <div class="progress-bar"><div class="progress-fill" id="steam-progress"></div></div>`;

    const progressEl = document.getElementById("steam-progress");

    try {
      const result = await window.EggSteamTrim.trimResourcesFile(file, (pct) => {
        if (progressEl) progressEl.style.width = `${pct}%`;
      });

      if (lastTrimBlobUrl) URL.revokeObjectURL(lastTrimBlobUrl);
      lastTrimBlobUrl = URL.createObjectURL(result.blob);

      out.className = "tool-output visible ok";
      out.innerHTML = `
        <strong>${
          currentLang === "es"
            ? "resources.bin recortado y verificado"
            : "resources.bin trimmed & verified"
        }</strong>
        <ul class="kv-list">
          <li>${currentLang === "es" ? "Archivos empaquetados" : "Packed files"}: <code>${result.fileCount}</code></li>
          <li>${currentLang === "es" ? "Idiomas" : "Languages"} (${result.languages.length}): <code>${result.languages.join(", ")}</code></li>
          <li>${currentLang === "es" ? "Tamaño final" : "Output size"}: <code>${formatBytes(result.totalBytes)}</code> (${result.totalBytes.toLocaleString()} B)</li>
          <li>${
            currentLang === "es"
              ? "Qué hacer ahora: copia el archivo <code>resources.bin</code> descargado dentro de la carpeta <code>ux0:data/eggoftime/</code> de tu PS Vita (junto a <code>CT.nds</code>), o selecciónalo en <code>Build_VPK.bat</code>."
              : "Next step: copy the downloaded <code>resources.bin</code> file into folder <code>ux0:data/eggoftime/</code> on your PS Vita (next to <code>CT.nds</code>), or select it inside <code>Build_VPK.bat</code>."
          }</li>
        </ul>
        <div style="margin-top:0.75rem">
          <a class="btn btn-teal btn-sm" href="${lastTrimBlobUrl}" download="resources.bin">
            ${currentLang === "es" ? "Descargar resources.bin" : "Download resources.bin"}
          </a>
        </div>`;
    } catch (err) {
      out.className = "tool-output visible err";
      out.textContent = err && err.message ? err.message : String(err);
    }
  }

  function wireLightbox() {
    const lightbox = document.getElementById("lightbox");
    const lbImg = document.getElementById("lightbox-img");
    const lbCap = document.getElementById("lightbox-caption");
    const closeBtn = document.getElementById("lightbox-close");
    if (!lightbox || !lbImg || !lbCap || !closeBtn) return;

    const close = () => lightbox.classList.remove("open");

    document.querySelectorAll("[data-lightbox]").forEach((card) => {
      card.addEventListener("click", () => {
        const img = card.querySelector("img");
        const cap = card.querySelector("figcaption");
        if (!img) return;
        lbImg.src = img.src;
        lbImg.alt = img.alt;
        if (cap) {
          const strong = cap.querySelector("strong");
          const span = cap.querySelector("span");
          if (strong && span) {
            lbCap.innerHTML = `<strong>${strong.textContent.trim()}</strong>${span.textContent.trim()}`;
          } else {
            lbCap.textContent = cap.textContent.trim();
          }
        } else {
          lbCap.textContent = img.alt;
        }
        lightbox.classList.add("open");
      });
    });

    closeBtn.addEventListener("click", close);
    lightbox.addEventListener("click", (e) => {
      if (e.target === lightbox) close();
    });
    document.addEventListener("keydown", (e) => {
      if (e.key === "Escape") close();
    });
  }

  document.addEventListener("DOMContentLoaded", () => {
    const guideLink = document.getElementById("source-guide-btn");
    if (guideLink) guideLink.href = BUILD_GUIDE_URL;

    document.querySelectorAll(".lang-btn").forEach((btn) => {
      btn.addEventListener("click", () => applyLanguage(btn.getAttribute("data-lang")));
    });

    wireDropzone("rom-dropzone", "rom-input", handleRomFile);
    wireDropzone("steam-dropzone", "steam-input", handleSteamFile);
    wireLightbox();

    applyLanguage(detectLang());
    fetchLatestRelease();
    document.addEventListener("visibilitychange", fetchLatestRelease);
    window.addEventListener("pageshow", fetchLatestRelease);
    window.setInterval(fetchLatestRelease, 5 * 60 * 1000);
  });
})();
