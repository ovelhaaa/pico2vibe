"use strict";

(() => {
  const CROSSFADE_SEC = 0.015;

  const els = {
    packFolderInput: document.getElementById("packFolderInput"),
    signalSelect: document.getElementById("signalSelect"),
    btnGainMatched: document.getElementById("btnGainMatched"),
    btnGainRaw: document.getElementById("btnGainRaw"),
    btnRevealKey: document.getElementById("btnRevealKey"),
    btnPlayPause: document.getElementById("btnPlayPause"),
    btnRestart: document.getElementById("btnRestart"),
    loopToggle: document.getElementById("loopToggle"),
    loopStartInput: document.getElementById("loopStartInput"),
    loopEndInput: document.getElementById("loopEndInput"),
    seekBar: document.getElementById("seekBar"),
    timeReadout: document.getElementById("timeReadout"),
    slotGrid: document.getElementById("slotGrid"),
    scoreTbody: document.getElementById("scoreTbody"),
    listenerInput: document.getElementById("listenerInput"),
    chainInput: document.getElementById("chainInput"),
    signalNotesInput: document.getElementById("signalNotesInput"),
    btnExportJson: document.getElementById("btnExportJson"),
    statusLine: document.getElementById("statusLine"),
    modeBadge: document.getElementById("modeBadge"),
    gainBadge: document.getElementById("gainBadge"),
    srBadge: document.getElementById("srBadge"),
  };

  const state = {
    generation: 0,
    playbackLoop: null,
    filesByRelPath: new Map(),
    blindManifest: null,
    namedManifest: null,
    answerKey: null,
    blindMode: true,
    revealed: false,
    gainMode: "level_matched", // "level_matched" | "raw"
    currentSignalIndex: 0,
    slots: [], // { id, fileRelPath, rawFileRelPath, isDry, buffer, source, gainNode, revealedName }
    activeSlotIndex: 0,
    audioCtx: null,
    isPlaying: false,
    durationSec: 0,
    startOffsetSec: 0,
    playbackStartedAtCtxSec: 0,
    rafId: null,
    evaluations: {}, // [signalName]: { notes: "", slots: { [slotId]: {...} } }
  };

  function setStatus(msg) {
    els.statusLine.textContent = msg;
  }

  function normalizeRelPath(file) {
    const raw = file.webkitRelativePath || file.name;
    const parts = raw.replace(/\\/g, "/").split("/");
    return parts.length > 1 ? parts.slice(1).join("/") : parts[0];
  }

  async function readJsonFile(relPath) {
    const file = state.filesByRelPath.get(relPath);
    if (!file) return null;
    return JSON.parse(await file.text());
  }

  function getActiveManifest() {
    if (state.blindMode && state.blindManifest) return state.blindManifest;
    return state.namedManifest;
  }

  function ensureEvalRecord(sigName, slotIds) {
    if (!state.evaluations[sigName]) {
      state.evaluations[sigName] = { notes: "", slots: {} };
    }
    const rec = state.evaluations[sigName];
    for (const id of slotIds) {
      if (!rec.slots[id]) {
        rec.slots[id] = {
          low_pulse: "",
          swirl: "",
          clarity: "",
          smoothness: "",
          treble_ease: "",
          rank: "",
          notes: "",
        };
      }
    }
    return rec;
  }

  function updateBadges() {
    if (state.blindMode && !state.revealed) {
      els.modeBadge.textContent = "Blind Mode";
      els.modeBadge.className = "badge badge-blind";
    } else if (state.revealed) {
      els.modeBadge.textContent = "Revealed";
      els.modeBadge.className = "badge badge-revealed";
    } else {
      els.modeBadge.textContent = "Named Mode";
      els.modeBadge.className = "badge";
    }
    els.gainBadge.textContent = state.gainMode === "level_matched" ? "Level-Matched" : "Raw";
    els.btnGainMatched.classList.toggle("active", state.gainMode === "level_matched");
    els.btnGainRaw.classList.toggle("active", state.gainMode === "raw");
  }

  function getCurrentPlayheadSec() {
    if (!state.isPlaying || !state.audioCtx) return state.startOffsetSec;
    const elapsed = Math.max(0, state.audioCtx.currentTime - state.playbackStartedAtCtxSec);
    const { loopOn, ls, le } = state.playbackLoop;
    let pos = state.startOffsetSec + elapsed;
    if (loopOn && le > ls) {
      if (pos >= le) {
        pos = ls + ((pos - ls) % (le - ls));
      }
    } else if (state.durationSec > 0 && pos >= state.durationSec) {
      pos = state.durationSec;
    }
    return pos;
  }

  function clampLoopStart() {
    const v = parseFloat(els.loopStartInput.value);
    if (!Number.isFinite(v) || v < 0) return 0;
    return Math.min(v, Math.max(0, state.durationSec - 0.02));
  }

  function clampLoopEnd() {
    const v = parseFloat(els.loopEndInput.value);
    const ls = clampLoopStart();
    if (!Number.isFinite(v) || v <= ls) return state.durationSec;
    return Math.min(v, state.durationSec);
  }

  function stopAudioNodes() {
    for (const s of state.slots) {
      if (s.source) {
        try {
          s.source.stop();
          s.source.disconnect();
        } catch (_) {}
        s.source = null;
      }
      if (s.gainNode) {
        try {
          s.gainNode.disconnect();
        } catch (_) {}
        s.gainNode = null;
      }
    }
    state.isPlaying = false;
    if (state.rafId !== null) {
      cancelAnimationFrame(state.rafId);
      state.rafId = null;
    }
    els.btnPlayPause.textContent = "Play [Space]";
  }

  async function ensureAudioContext() {
    if (!state.audioCtx) {
      const Ctx = window.AudioContext || window.webkitAudioContext;
      state.audioCtx = new Ctx();
    }
    if (state.audioCtx.state === "suspended") {
      await state.audioCtx.resume();
    }
  }

  async function decodeSlotFile(relPath) {
    const file = state.filesByRelPath.get(relPath);
    if (!file) {
      throw new Error(`Missing WAV file in selected folder: ${relPath}`);
    }
    const arr = await file.arrayBuffer();
    return await state.audioCtx.decodeAudioData(arr.slice(0));
  }

  async function loadCurrentSignal(preservePositionSec = 0, resumePlayback = false) {
    const generation = resetSignal();
    const manifest = getActiveManifest();
    if (!manifest || !manifest.signals.length) return;
    const sig = manifest.signals[state.currentSignalIndex];
    if (!sig) return;

    await ensureAudioContext();
    if (generation !== state.generation) return;
    setStatus(`Decoding ${sig.signal} (${state.gainMode})...`);

    const slotSpecs = [];
    if (state.blindMode && state.blindManifest) {
      slotSpecs.push({
        id: "00_dry_reference",
        label: "Dry Reference",
        isDry: true,
        matchedPath: sig.dry_file,
        rawPath: sig.raw_dry_file || sig.dry_file,
        keyName: "00_dry_reference.wav",
      });
      for (const c of sig.candidates) {
        slotSpecs.push({
          id: c.id,
          label: c.id,
          isDry: false,
          matchedPath: c.file,
          rawPath: c.raw_file || c.file,
          keyName: `${c.id}.wav`,
        });
      }
    } else {
      for (const c of sig.conditions) {
        slotSpecs.push({
          id: c.id,
          label: c.id,
          isDry: !!c.is_dry,
          matchedPath: `named/level_matched/${sig.signal}/${c.id}.wav`,
          rawPath: `named/raw/${sig.signal}/${c.id}.wav`,
          keyName: null,
        });
      }
    }

    const decoded = [];
    let maxDur = 0;
    for (const sp of slotSpecs) {
      const pathToLoad = state.gainMode === "raw" ? sp.rawPath : sp.matchedPath;
      const buf = await decodeSlotFile(pathToLoad);
      if (generation !== state.generation) return;
      maxDur = Math.max(maxDur, buf.duration);
      const revealedName =
        state.revealed && state.answerKey && state.answerKey.signals[sig.signal]
          ? state.answerKey.signals[sig.signal][sp.keyName] || (sp.isDry ? "A_dry" : "")
          : null;
      decoded.push({
        ...sp,
        buffer: buf,
        source: null,
        gainNode: null,
        revealedName,
      });
    }

    state.slots = decoded;
    state.durationSec = maxDur;
    if (state.activeSlotIndex >= state.slots.length) {
      state.activeSlotIndex = 0;
    }

    els.srBadge.textContent = `SR: ${sig.sample_rate_hz} Hz`;
    els.loopStartInput.max = maxDur.toFixed(2);
    els.loopEndInput.max = maxDur.toFixed(2);
    if (parseFloat(els.loopEndInput.value) <= 0 || parseFloat(els.loopEndInput.value) > maxDur) {
      els.loopStartInput.value = "0.00";
      els.loopEndInput.value = maxDur.toFixed(2);
    }
    state.startOffsetSec = Math.min(Math.max(0, preservePositionSec), Math.max(0, maxDur - 0.01));
    els.seekBar.max = Math.max(0.001, maxDur).toFixed(3);
    els.seekBar.value = state.startOffsetSec.toFixed(3);
    els.timeReadout.textContent = `${state.startOffsetSec.toFixed(2)}s / ${maxDur.toFixed(2)}s`;

    const hasRaw =
      state.blindMode && state.blindManifest
        ? Boolean(sig.raw_dry_file && state.filesByRelPath.has(sig.raw_dry_file))
        : true;
    els.btnGainRaw.disabled = !hasRaw;
    els.btnGainMatched.disabled = false;
    els.btnPlayPause.disabled = false;
    els.btnRestart.disabled = false;
    els.loopStartInput.disabled = false;
    els.loopEndInput.disabled = false;
    els.seekBar.disabled = false;
    els.btnExportJson.disabled = false;
    els.btnRevealKey.disabled = !state.filesByRelPath.has("answer_key.json");

    renderSlots();
    renderScoreTable(sig.signal);
    updateBadges();
    setStatus(`Loaded ${sig.signal}: ${state.slots.length} sample-aligned tracks ready.`);

    if (resumePlayback) {
      await startPlayback(state.startOffsetSec);
    }
  }

  async function startPlayback(offsetSec) {
    if (!state.slots.length) return;
    const generation = state.generation;
    await ensureAudioContext();
    if (generation !== state.generation) return;
    stopAudioNodes();

    const ls = clampLoopStart();
    const le = clampLoopEnd();
    const loopOn = els.loopToggle.checked && le > ls;
    state.playbackLoop = { loopOn, ls, le };
    let offset = Math.max(0, offsetSec);
    if (loopOn && offset >= le) offset = ls;
    if (!loopOn && offset >= state.durationSec) offset = 0;

    const when = state.audioCtx.currentTime + 0.04;
    state.startOffsetSec = offset;
    state.playbackStartedAtCtxSec = when;

    state.slots.forEach((slot, idx) => {
      const src = state.audioCtx.createBufferSource();
      src.buffer = slot.buffer;
      src.loop = loopOn;
      if (loopOn) {
        src.loopStart = ls;
        src.loopEnd = le;
      }
      const gain = state.audioCtx.createGain();
      slot.from = slot.to = idx === state.activeSlotIndex ? 1 : 0;
      slot.rampStart = when;
      gain.gain.setValueAtTime(slot.from, when);
      src.connect(gain).connect(state.audioCtx.destination);
      src.start(when, offset);
      slot.source = src;
      slot.gainNode = gain;
    });

    state.isPlaying = true;
    els.btnPlayPause.textContent = "Pause [Space]";
    tickPlayhead();
  }

  function tickPlayhead() {
    if (!state.isPlaying) return;
    const pos = getCurrentPlayheadSec();
    els.seekBar.value = pos.toFixed(3);
    els.timeReadout.textContent = `${pos.toFixed(2)}s / ${state.durationSec.toFixed(2)}s`;
    if (!state.playbackLoop.loopOn && pos >= state.durationSec) {
      stopAudioNodes();
      state.startOffsetSec = 0;
      els.seekBar.value = "0";
      els.timeReadout.textContent = `0.00s / ${state.durationSec.toFixed(2)}s`;
      return;
    }
    state.rafId = requestAnimationFrame(tickPlayhead);
  }

  function switchActiveSlot(newIndex) {
    if (newIndex < 0 || newIndex >= state.slots.length) return;
    const oldIndex = state.activeSlotIndex;
    state.activeSlotIndex = newIndex;
    if (state.isPlaying && state.audioCtx && oldIndex !== newIndex) {
      // Retarget all ramps together, including any slot still fading out.
      const now = Math.max(state.audioCtx.currentTime, state.playbackStartedAtCtxSec);
      state.slots.forEach((slot, idx) => {
        const t = Math.min(1, Math.max(0, (now - slot.rampStart) / CROSSFADE_SEC));
        const held = slot.from + t * (slot.to - slot.from);
        const gain = slot.gainNode.gain;
        gain.cancelScheduledValues(now);
        gain.setValueAtTime(held, now);
        slot.rampStart = now;
        slot.from = held;
        slot.to = idx === newIndex ? 1 : 0;
        gain.linearRampToValueAtTime(slot.to, now + CROSSFADE_SEC);
      });
    }
    renderSlots();
  }

  function renderSlots() {
    els.slotGrid.innerHTML = "";
    state.slots.forEach((slot, idx) => {
      const btn = document.createElement("button");
      btn.type = "button";
      btn.className = "slot-btn" + (slot.isDry ? " is-dry" : "") + (idx === state.activeSlotIndex ? " active" : "");
      const title = document.createElement("span");
      title.className = "slot-title";
      title.textContent = slot.isDry ? "[0] Dry Reference" : `[${idx}] ${slot.label}`;
      const sub = document.createElement("span");
      sub.className = "slot-sub";
      sub.textContent = slot.revealedName ? slot.revealedName : slot.isDry ? "Reference bypass" : "Blind slot";
      btn.appendChild(title);
      btn.appendChild(sub);
      btn.addEventListener("click", () => switchActiveSlot(idx));
      els.slotGrid.appendChild(btn);
    });
  }

  function renderScoreTable(sigName) {
    const rec = ensureEvalRecord(
      sigName,
      state.slots.map((s) => s.id)
    );
    els.signalNotesInput.value = rec.notes || "";
    els.signalNotesInput.oninput = () => {
      rec.notes = els.signalNotesInput.value;
    };

    els.scoreTbody.innerHTML = "";
    for (const slot of state.slots) {
      if (slot.isDry) continue;
      const sr = rec.slots[slot.id];
      const tr = document.createElement("tr");
      const nameTd = document.createElement("td");
      nameTd.textContent = slot.revealedName ? `${slot.label} (${slot.revealedName})` : slot.label;
      tr.appendChild(nameTd);

      const numFields = [
        ["low_pulse", 1, 5],
        ["swirl", 1, 5],
        ["clarity", 1, 5],
        ["smoothness", 1, 5],
        ["treble_ease", 1, 5],
        ["rank", 1, Math.max(1, state.slots.length - 1)],
      ];
      for (const [key, minV, maxV] of numFields) {
        const td = document.createElement("td");
        const inp = document.createElement("input");
        inp.type = "number";
        inp.min = String(minV);
        inp.max = String(maxV);
        inp.value = sr[key];
        inp.addEventListener("input", () => {
          sr[key] = inp.value;
        });
        td.appendChild(inp);
        tr.appendChild(td);
      }

      const noteTd = document.createElement("td");
      const noteInp = document.createElement("input");
      noteInp.type = "text";
      noteInp.value = sr.notes;
      noteInp.placeholder = "Per-slot notes...";
      noteInp.addEventListener("input", () => {
        sr.notes = noteInp.value;
      });
      noteTd.appendChild(noteInp);
      tr.appendChild(noteTd);
      els.scoreTbody.appendChild(tr);
    }
  }

  function resetSignal() {
    stopAudioNodes();
    state.slots = [];
    state.startOffsetSec = state.durationSec = 0;
    els.slotGrid.innerHTML = els.scoreTbody.innerHTML = "";
    els.timeReadout.textContent = "0.00s / 0.00s";
    els.seekBar.value = "0";
    for (const control of [els.btnGainMatched, els.btnGainRaw, els.btnPlayPause,
      els.btnRestart, els.loopStartInput, els.loopEndInput, els.seekBar,
      els.btnExportJson, els.btnRevealKey]) control.disabled = true;
    return ++state.generation;
  }

  async function handleFolderSelect(fileList) {
    const generation = resetSignal();
    els.signalSelect.innerHTML = "";
    els.signalSelect.disabled = true;
    state.gainMode = "level_matched";
    state.filesByRelPath.clear();
    state.blindManifest = null;
    state.namedManifest = null;
    state.answerKey = null;
    state.revealed = false;
    state.evaluations = {};

    for (const f of fileList) {
      state.filesByRelPath.set(normalizeRelPath(f), f);
    }

    const blind = await readJsonFile("blind_manifest.json");
    if (generation !== state.generation) return;
    state.blindManifest = blind;
    if (!state.blindManifest) {
      const named = await readJsonFile("manifest.json");
      if (generation !== state.generation) return;
      state.namedManifest = named;
      state.blindMode = false;
    } else {
      state.blindMode = true;
    }

    const manifest = getActiveManifest();
    if (!manifest || !Array.isArray(manifest.signals) || !manifest.signals.length) {
      setStatus("Could not find blind_manifest.json or manifest.json in selected folder.");
      return;
    }

    els.signalSelect.innerHTML = "";
    manifest.signals.forEach((sig, idx) => {
      const opt = document.createElement("option");
      opt.value = String(idx);
      opt.textContent = `${sig.signal} (${sig.sample_rate_hz} Hz${sig.synthetic ? ", synthetic" : ", user DI"})`;
      els.signalSelect.appendChild(opt);
    });
    els.signalSelect.disabled = false;
    state.currentSignalIndex = 0;
    state.activeSlotIndex = 0;
    els.loopEndInput.value = "0.00";
    await loadCurrentSignal(0, false);
  }

  els.packFolderInput.addEventListener("change", (e) => {
    if (e.target.files && e.target.files.length) {
      handleFolderSelect(e.target.files).catch((err) => setStatus(`Error: ${err.message}`));
    }
  });

  els.signalSelect.addEventListener("change", () => {
    state.currentSignalIndex = parseInt(els.signalSelect.value, 10) || 0;
    state.activeSlotIndex = 0;
    els.loopEndInput.value = "0.00";
    loadCurrentSignal(0, false).catch((err) => setStatus(`Error: ${err.message}`));
  });

  async function switchGainMode(nextMode) {
    if (state.gainMode === nextMode) return;
    const wasPlaying = state.isPlaying;
    const pos = getCurrentPlayheadSec();
    state.gainMode = nextMode;
    await loadCurrentSignal(pos, wasPlaying);
  }

  els.btnGainMatched.addEventListener("click", () => {
    switchGainMode("level_matched").catch((err) => setStatus(`Error: ${err.message}`));
  });
  els.btnGainRaw.addEventListener("click", () => {
    switchGainMode("raw").catch((err) => setStatus(`Error: ${err.message}`));
  });

  els.btnPlayPause.addEventListener("click", () => {
    if (state.isPlaying) {
      state.startOffsetSec = getCurrentPlayheadSec();
      stopAudioNodes();
    } else {
      startPlayback(state.startOffsetSec).catch((err) => setStatus(`Playback error: ${err.message}`));
    }
  });

  els.btnRestart.addEventListener("click", () => {
    const startAt = els.loopToggle.checked ? clampLoopStart() : 0;
    startPlayback(startAt).catch((err) => setStatus(`Playback error: ${err.message}`));
  });

  els.seekBar.addEventListener("input", () => {
    const v = parseFloat(els.seekBar.value) || 0;
    state.startOffsetSec = v;
    els.timeReadout.textContent = `${v.toFixed(2)}s / ${state.durationSec.toFixed(2)}s`;
    if (state.isPlaying) {
      startPlayback(v).catch((err) => setStatus(`Seek error: ${err.message}`));
    }
  });

  [els.loopToggle, els.loopStartInput, els.loopEndInput].forEach((el) => {
    el.addEventListener("change", () => {
      if (state.isPlaying) {
        const pos = getCurrentPlayheadSec();
        startPlayback(pos).catch((err) => setStatus(`Loop update error: ${err.message}`));
      }
    });
  });

  els.btnRevealKey.addEventListener("click", async () => {
    if (!state.filesByRelPath.has("answer_key.json")) return;
    if (!state.revealed) {
      const ok = window.confirm(
        "Reveal candidate identities from answer_key.json? Make sure you finished scoring first."
      );
      if (!ok) return;
      const generation = state.generation;
      const key = await readJsonFile("answer_key.json");
      if (generation !== state.generation) return;
      const packId = getActiveManifest()?.listening_pack_id;
      if (!key?.signals || typeof packId !== "string" || !packId.trim() ||
          key.listening_pack_id !== packId) {
        setStatus("Answer key does not match this listening pack.");
        return;
      }
      state.answerKey = key;
      state.revealed = true;
      const sig = getActiveManifest().signals[state.currentSignalIndex];
      state.slots.forEach((slot) => {
        const m = state.answerKey?.signals?.[sig.signal];
        if (m) slot.revealedName = m[slot.keyName] || (slot.isDry ? "A_dry" : null);
      });
      renderSlots();
      renderScoreTable(sig.signal);
      updateBadges();
      setStatus("Candidate identities revealed from answer_key.json.");
    }
  });

  els.btnExportJson.addEventListener("click", () => {
    const manifest = getActiveManifest();
    const payload = {
      schema_version: "pico2vibe.listening_evaluation.v1",
      exported_at: new Date().toISOString(),
      listener: els.listenerInput.value.trim(),
      playback_chain: els.chainInput.value.trim(),
      blind_mode: state.blindMode,
      identities_revealed_at_export: state.revealed,
      listening_pack_id: manifest?.listening_pack_id || null,
      set_mode: manifest?.set_mode || "",
      group: manifest?.group || "",
      evaluations: state.evaluations,
      revealed_answer_key: state.revealed ? state.answerKey : null,
    };
    const blob = new Blob([JSON.stringify(payload, null, 2)], { type: "application/json" });
    const a = document.createElement("a");
    a.href = URL.createObjectURL(blob);
    a.download = "m5-1-listening-evaluation.json";
    a.click();
    URL.revokeObjectURL(a.href);
    setStatus("Exported evaluation results as m5-1-listening-evaluation.json.");
  });

  window.addEventListener("keydown", (e) => {
    if (e.target && (e.target.tagName === "INPUT" || e.target.tagName === "SELECT")) return;
    if (e.code === "Space" && !els.btnPlayPause.disabled) {
      e.preventDefault();
      els.btnPlayPause.click();
    } else if (/^[0-9]$/.test(e.key)) {
      const idx = parseInt(e.key, 10);
      if (idx < state.slots.length) switchActiveSlot(idx);
    }
  });
})();
