(() => {
  "use strict";

  const ARC_MAGIC = "ARC1";
  const LCG_SEED_BASE = 0x19000000;
  const LCG_MULT = 0x41c64e6d;
  const LCG_INC = 12345;

  function xorMask(bytes, seed) {
    const out = new Uint8Array(bytes.length);
    let state = (LCG_SEED_BASE + seed) >>> 0;
    for (let i = 0; i < bytes.length; i++) {
      state = (Math.imul(state, LCG_MULT) + LCG_INC) >>> 0;
      out[i] = bytes[i] ^ ((state >>> 24) & 0xff);
    }
    return out;
  }

  async function transformStream(bytes, streamInstance) {
    const writer = streamInstance.writable.getWriter();
    const writePromise = writer.write(bytes).then(() => writer.close());
    const reader = streamInstance.readable.getReader();
    const chunks = [];
    let total = 0;
    while (true) {
      const { value, done } = await reader.read();
      if (done) break;
      chunks.push(value);
      total += value.byteLength;
    }
    await writePromise;
    const out = new Uint8Array(total);
    let pos = 0;
    for (const chunk of chunks) {
      out.set(chunk, pos);
      pos += chunk.byteLength;
    }
    return out;
  }

  async function gunzip(bytes) {
    if (typeof DecompressionStream === "undefined") {
      throw new Error("DecompressionStream('gzip') is not supported in this browser.");
    }
    return transformStream(bytes, new DecompressionStream("gzip"));
  }

  async function gzip(bytes) {
    if (typeof CompressionStream === "undefined") {
      throw new Error("CompressionStream('gzip') is not supported in this browser.");
    }
    return transformStream(bytes, new CompressionStream("gzip"));
  }

  function readAscii4(bytes, offset) {
    return String.fromCharCode(
      bytes[offset],
      bytes[offset + 1],
      bytes[offset + 2],
      bytes[offset + 3]
    );
  }

  function isLocalizeMsg(name) {
    if (!name.startsWith("Localize/")) return false;
    const slash = name.indexOf("/", 9);
    return slash > 9 && name.slice(slash, slash + 5) === "/msg/";
  }

  async function readSlice(file, offset, size) {
    const end = offset + size;
    if (offset < 0 || size < 0 || end > file.size) {
      throw new Error(`Out-of-bounds read at 0x${offset.toString(16)} (${size} bytes).`);
    }
    const buf = await file.slice(offset, end).arrayBuffer();
    return new Uint8Array(buf);
  }

  async function unpackBlockFromFile(file, offset, size) {
    if (size < 4) {
      throw new Error(`Invalid ARC1 block size at 0x${offset.toString(16)}.`);
    }
    const masked = await readSlice(file, offset, size);
    const unmasked = xorMask(masked, offset);
    const dv = new DataView(unmasked.buffer, unmasked.byteOffset, unmasked.byteLength);
    const expectedLen = dv.getUint32(0, false);
    const payload = await gunzip(unmasked.subarray(4));
    if (payload.byteLength !== expectedLen) {
      throw new Error(
        `Decompressed length mismatch at 0x${offset.toString(16)}: header=${expectedLen}, actual=${payload.byteLength}`
      );
    }
    return { unmasked, payload };
  }

  async function packBlock(payload, offset) {
    const gz = await gzip(payload);
    const unmasked = new Uint8Array(4 + gz.byteLength);
    const dv = new DataView(unmasked.buffer);
    dv.setUint32(0, payload.byteLength, false);
    unmasked.set(gz, 4);
    return xorMask(unmasked, offset);
  }

  async function trimResourcesFile(file, onProgress) {
    const report = typeof onProgress === "function" ? onProgress : () => {};
    if (file.size < 16) {
      throw new Error("File is too small (< 16 bytes) to be a valid ARC1 resources.bin.");
    }

    report(2);
    const rawHdr = await readSlice(file, 0, 16);
    const hdr = xorMask(rawHdr, 0);
    const magic = readAscii4(hdr, 0);
    if (magic !== ARC_MAGIC) {
      throw new Error(`Invalid ARC1 header magic: "${magic}" (expected "ARC1").`);
    }

    const hdrDv = new DataView(hdr.buffer, hdr.byteOffset, hdr.byteLength);
    const headerUnk = hdrDv.getUint32(4, true);
    const listOff = hdrDv.getUint32(8, true);
    const listSize = hdrDv.getUint32(12, true);

    const { payload: flist } = await unpackBlockFromFile(file, listOff, listSize);
    const flistDv = new DataView(flist.buffer, flist.byteOffset, flist.byteLength);
    const count = flistDv.getUint32(0, true);
    if (count > Math.floor((flist.byteLength - 4) / 12)) {
      throw new Error("Corrupt ARC1 file list count.");
    }

    const decoder = new TextDecoder("utf-8");
    const matches = [];
    for (let i = 0; i < count; i++) {
      const base = 4 + 12 * i;
      const nameOff = flistDv.getUint32(base, true);
      const off = flistDv.getUint32(base + 4, true);
      const sz = flistDv.getUint32(base + 8, true);
      let end = nameOff;
      while (end < flist.byteLength && flist[end] !== 0) end++;
      const name = decoder.decode(flist.subarray(nameOff, end));
      if (isLocalizeMsg(name)) {
        matches.push({ name, off, sz });
      }
    }

    if (matches.length === 0) {
      throw new Error("No Localize/*/msg/ entries found in this resources.bin.");
    }

    matches.sort((a, b) => (a.name < b.name ? -1 : a.name > b.name ? 1 : 0));

    const selected = [];
    const langsSet = new Set();
    for (let i = 0; i < matches.length; i++) {
      const m = matches[i];
      const { unmasked } = await unpackBlockFromFile(file, m.off, m.sz);
      selected.push({ name: m.name, unmasked });
      langsSet.add(m.name.split("/")[1]);
      if (i % 24 === 0 || i === matches.length - 1) {
        report(10 + Math.round(((i + 1) / matches.length) * 75));
      }
    }

    const encoder = new TextEncoder();
    let totalBlockBytes = 0;
    const encodedNames = [];
    let namesTotal = 0;
    for (const item of selected) {
      totalBlockBytes += item.unmasked.byteLength;
      const nb = encoder.encode(item.name);
      encodedNames.push(nb);
      namesTotal += nb.byteLength + 1;
    }

    const namesBase = 4 + 12 * selected.length;
    const listPayload = new Uint8Array(namesBase + namesTotal);
    const listPayloadDv = new DataView(listPayload.buffer);
    listPayloadDv.setUint32(0, selected.length, true);

    const blocksSection = new Uint8Array(totalBlockBytes);
    let blockCursor = 0;
    let nameCursor = namesBase;

    for (let i = 0; i < selected.length; i++) {
      const blockOff = 16 + blockCursor;
      const maskedBlock = xorMask(selected[i].unmasked, blockOff);
      blocksSection.set(maskedBlock, blockCursor);

      const recBase = 4 + 12 * i;
      listPayloadDv.setUint32(recBase, nameCursor, true);
      listPayloadDv.setUint32(recBase + 4, blockOff, true);
      listPayloadDv.setUint32(recBase + 8, maskedBlock.byteLength, true);

      const nb = encodedNames[i];
      listPayload.set(nb, nameCursor);
      listPayload[nameCursor + nb.byteLength] = 0;

      blockCursor += maskedBlock.byteLength;
      nameCursor += nb.byteLength + 1;
    }

    report(90);
    const newListOff = 16 + blocksSection.byteLength;
    const packedList = await packBlock(listPayload, newListOff);

    const outBytes = new Uint8Array(newListOff + packedList.byteLength);
    const rawNewHdr = new Uint8Array(16);
    rawNewHdr[0] = 0x41; // 'A'
    rawNewHdr[1] = 0x52; // 'R'
    rawNewHdr[2] = 0x43; // 'C'
    rawNewHdr[3] = 0x31; // '1'
    const newHdrDv = new DataView(rawNewHdr.buffer);
    newHdrDv.setUint32(4, headerUnk, true);
    newHdrDv.setUint32(8, newListOff, true);
    newHdrDv.setUint32(12, packedList.byteLength, true);

    outBytes.set(xorMask(rawNewHdr, 0), 0);
    outBytes.set(blocksSection, 16);
    outBytes.set(packedList, newListOff);

    // Round-trip verification of output header & file list
    const verifyBlob = new Blob([outBytes], { type: "application/octet-stream" });
    const vHdr = xorMask(await readSlice(verifyBlob, 0, 16), 0);
    if (readAscii4(vHdr, 0) !== ARC_MAGIC) {
      throw new Error("Verification failed: output ARC1 magic mismatch.");
    }
    const vDv = new DataView(vHdr.buffer, vHdr.byteOffset, vHdr.byteLength);
    const vListOff = vDv.getUint32(8, true);
    const vListSize = vDv.getUint32(12, true);
    const { payload: vFlist } = await unpackBlockFromFile(verifyBlob, vListOff, vListSize);
    const vCount = new DataView(vFlist.buffer, vFlist.byteOffset, vFlist.byteLength).getUint32(0, true);
    if (vCount !== selected.length) {
      throw new Error(`Verification failed: count ${vCount} != ${selected.length}`);
    }

    report(100);
    return {
      blob: verifyBlob,
      fileCount: selected.length,
      languages: Array.from(langsSet).sort(),
      totalBytes: outBytes.byteLength
    };
  }

  window.EggSteamTrim = {
    xorMask,
    trimResourcesFile
  };
})();
