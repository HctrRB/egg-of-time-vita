(() => {
  "use strict";

  const KNOWN_ROMS = {
    a6c69d789a6f2e31b27fba950423bea3c2f30a37: {
      region: "Europe",
      code: "YQUP",
      languages: "English, Français",
      vitaNoteEs: "ROM principal verificada para PS Vita (128 MiB).",
      vitaNoteEn: "Primary verified ROM for PS Vita (128 MiB)."
    },
    "11f9e8204e484eab42181b210c9f214584be75bf": {
      region: "USA",
      code: "YQUE",
      languages: "English, Français",
      vitaNoteEs: "Compatible compilando con -DEGG_EXTRACT para esta región.",
      vitaNoteEn: "Supported when built with -DEGG_EXTRACT for this region."
    },
    afc91a3f1f6c1bd02845b76416239e4dabfae19f: {
      region: "Japan",
      code: "YQUJ",
      languages: "日本語, English",
      vitaNoteEs: "Compatible compilando con -DEGG_EXTRACT para esta región.",
      vitaNoteEn: "Supported when built with -DEGG_EXTRACT for this region."
    }
  };

  function toHex(buffer) {
    const bytes = new Uint8Array(buffer);
    let out = "";
    for (let i = 0; i < bytes.length; i++) {
      out += bytes[i].toString(16).padStart(2, "0");
    }
    return out;
  }

  function readAscii(bytes, start, len) {
    let out = "";
    for (let i = start; i < start + len && i < bytes.length; i++) {
      const c = bytes[i];
      if (c === 0) break;
      out += c >= 32 && c < 127 ? String.fromCharCode(c) : ".";
    }
    return out.trim();
  }

  async function inspectRomFile(file) {
    if (!window.crypto || !window.crypto.subtle) {
      throw new Error("Web Crypto API unavailable (requires HTTPS or localhost).");
    }
    const headerBuf = await file.slice(0, 32).arrayBuffer();
    const headerBytes = new Uint8Array(headerBuf);
    const title = readAscii(headerBytes, 0, 12);
    const gameCode = readAscii(headerBytes, 12, 4);

    const fullBuf = await file.arrayBuffer();
    const digest = await window.crypto.subtle.digest("SHA-1", fullBuf);
    const sha1 = toHex(digest);
    const match = KNOWN_ROMS[sha1] || null;

    return {
      fileName: file.name,
      size: file.size,
      title,
      gameCode,
      sha1,
      match
    };
  }

  window.EggRomCheck = {
    KNOWN_ROMS,
    inspectRomFile
  };
})();
