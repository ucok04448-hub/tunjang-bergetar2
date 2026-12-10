/**
 * RAILSAFE-EH Smart Monitoring Dashboard
 * - Terhubung otomatis ke Backend API (/api/state, /api/telemetry, /api/stream) jika tersedia
 * - Fallback otomatis ke Simulator Node IoT lokal di browser jika dibuka via file://
 * - Mengimplementasikan logika "Transmit HANYA saat ada perubahan kemiringan"
 */

(() => {
  const THRESHOLD_WASPADA = 2.0;
  const THRESHOLD_BAHAYA  = 5.0;
  const MAX_HISTORY       = 45;
  const MAX_LOGS          = 80;

  // State aplikasi
  const state = {
    backendOnline: false,
    soundEnabled: true,
    acknowledgedDanger: false,
    selectedNodeId: 'RAIL-NODE-01',
    deadband: 0.75,
    simHarvesterMw: 14,
    simTargetPitch: 0.0,
    simTargetRoll: 0.0,
    nodes: {
      'RAIL-NODE-01': createDefaultNode('RAIL-NODE-01', 'KM 12+400 Sektor A', 4.35, 0.10, -0.11),
      'RAIL-NODE-02': createDefaultNode('RAIL-NODE-02', 'KM 15+100 Jembatan B', 4.62, 0.18, 0.09),
      'RAIL-NODE-03': createDefaultNode('RAIL-NODE-03', 'KM 18+750 Tebing C', 4.10, -0.15, 0.12),
    },
    logs: [],
  };

  function createDefaultNode(id, loc, vcap, pitch, roll) {
    const delta = calcDelta(pitch, roll);
    return {
      id,
      loc,
      pitch,
      roll,
      delta,
      vcap,
      harvestMw: 14.2,
      status: evalStatus(delta),
      lastTxPitch: pitch,
      lastTxRoll: roll,
      lastTxStatus: evalStatus(delta),
      lastTxTime: new Date().toLocaleTimeString('id-ID'),
      txCount: 1,
      savedCount: 12,
      mcuMode: 'DEEP SLEEP',
      txActive: false,
      history: Array.from({ length: 16 }, () => ({
        delta: Number((delta + (Math.random() * 0.08 - 0.04)).toFixed(2)),
        vcap: Number(vcap.toFixed(2)),
        tx: false,
      })),
    };
  }

  function calcDelta(pitch, roll) {
    return Number(Math.sqrt(pitch * pitch + roll * roll).toFixed(2));
  }

  function evalStatus(delta) {
    if (delta >= THRESHOLD_BAHAYA) return 'BAHAYA';
    if (delta >= THRESHOLD_WASPADA) return 'WASPADA';
    return 'NORMAL';
  }

  // -------------------- AUDIO ALARM (WEB AUDIO API) --------------------
  let audioCtx = null;
  let lastBeepAt = 0;

  function playDangerBeep() {
    if (!state.soundEnabled || state.acknowledgedDanger) return;
    const now = Date.now();
    if (now - lastBeepAt < 2500) return;
    lastBeepAt = now;
    try {
      audioCtx = audioCtx || new (window.AudioContext || window.webkitAudioContext)();
      const osc = audioCtx.createOscillator();
      const gain = audioCtx.createGain();
      osc.type = 'sawtooth';
      osc.frequency.setValueAtTime(880, audioCtx.currentTime);
      osc.frequency.setValueAtTime(660, audioCtx.currentTime + 0.16);
      gain.gain.setValueAtTime(0.08, audioCtx.currentTime);
      gain.gain.exponentialRampToValueAtTime(0.001, audioCtx.currentTime + 0.35);
      osc.connect(gain);
      gain.connect(audioCtx.destination);
      osc.start();
      osc.stop(audioCtx.currentTime + 0.36);
    } catch (_) {
      // Abaikan jika browser memblokir audio sebelum interaksi user
    }
  }

  // -------------------- ELEMEN DOM --------------------
  const el = {
    connBadge: document.getElementById('connBadge'),
    connText: document.getElementById('connText'),
    btnSound: document.getElementById('btnSound'),
    soundState: document.getElementById('soundState'),
    btnExportCsv: document.getElementById('btnExportCsv'),
    liveClock: document.getElementById('liveClock'),
    alertBanner: document.getElementById('alertBanner'),
    globalStatusBadge: document.getElementById('globalStatusBadge'),
    globalStatusDesc: document.getElementById('globalStatusDesc'),
    btnAck: document.getElementById('btnAck'),

    txPulseBadge: document.getElementById('txPulseBadge'),
    txPulseText: document.getElementById('txPulseText'),
    valHarvestPower: document.getElementById('valHarvestPower'),
    subHarvester: document.getElementById('subHarvester'),
    valVcap: document.getElementById('valVcap'),
    capBarFill: document.getElementById('capBarFill'),
    subSupercap: document.getElementById('subSupercap'),
    valMcuMode: document.getElementById('valMcuMode'),
    subMcu: document.getElementById('subMcu'),
    valDeltaTilt: document.getElementById('valDeltaTilt'),
    subAccel: document.getElementById('subAccel'),
    valTxState: document.getElementById('valTxState'),
    subTx: document.getElementById('subTx'),
    pipeTx: document.getElementById('pipeTx'),
    pipeMcu: document.getElementById('pipeMcu'),
    pipeAccel: document.getElementById('pipeAccel'),

    nodeCards: document.getElementById('nodeCards'),
    kpiTotalCycles: document.getElementById('kpiTotalCycles'),
    kpiTxSent: document.getElementById('kpiTxSent'),
    kpiTxSaved: document.getElementById('kpiTxSaved'),
    kpiPowerSavedPct: document.getElementById('kpiPowerSavedPct'),

    selectedNodeTitle: document.getElementById('selectedNodeTitle'),
    nodeStatusPill: document.getElementById('nodeStatusPill'),
    railAssembly: document.getElementById('railAssembly'),
    obstacleMarker: document.getElementById('obstacleMarker'),
    svgAngleText: document.getElementById('svgAngleText'),
    detailPitch: document.getElementById('detailPitch'),
    detailRoll: document.getElementById('detailRoll'),
    detailDelta: document.getElementById('detailDelta'),
    detailLastTx: document.getElementById('detailLastTx'),

    tiltChart: document.getElementById('tiltChart'),
    vcapChart: document.getElementById('vcapChart'),

    simAutoTick: document.getElementById('simAutoTick'),
    simPitchSlider: document.getElementById('simPitchSlider'),
    simRollSlider: document.getElementById('simRollSlider'),
    simVibSlider: document.getElementById('simVibSlider'),
    simDeadbandSlider: document.getElementById('simDeadbandSlider'),
    simPitchVal: document.getElementById('simPitchVal'),
    simRollVal: document.getElementById('simRollVal'),
    simVibVal: document.getElementById('simVibVal'),
    simDeadbandVal: document.getElementById('simDeadbandVal'),
    btnResetBaseline: document.getElementById('btnResetBaseline'),
    btnClearLogs: document.getElementById('btnClearLogs'),
    logTableBody: document.getElementById('logTableBody'),
  };

  // -------------------- LOGIKA INTI TELEMETRI & HEMAT DAYA --------------------
  function pushLog(entry) {
    state.logs.unshift(entry);
    if (state.logs.length > MAX_LOGS) state.logs.pop();
  }

  function applyIncomingPacket(pkt, fromBackend = false) {
    const id = pkt.id || 'RAIL-NODE-01';
    if (!state.nodes[id]) {
      state.nodes[id] = createDefaultNode(id, pkt.loc || 'Sektor Rel Baru', pkt.vcap || 4.0, pkt.pitch || 0, pkt.roll || 0);
    }
    const node = state.nodes[id];
    const pitch = Number(pkt.pitch ?? node.pitch);
    const roll  = Number(pkt.roll ?? node.roll);
    const delta = Number(pkt.delta ?? calcDelta(pitch, roll));
    const vcap  = Number(pkt.vcap ?? node.vcap);
    const status = pkt.status || evalStatus(delta);

    node.loc = pkt.loc || node.loc;
    node.pitch = pitch;
    node.roll = roll;
    node.delta = delta;
    node.vcap = vcap;
    node.status = status;
    node.lastTxPitch = pitch;
    node.lastTxRoll = roll;
    node.lastTxStatus = status;
    node.lastTxTime = pkt.time || new Date().toLocaleTimeString('id-ID');
    if (typeof pkt.tx_count === 'number') node.txCount = pkt.tx_count;
    else node.txCount += 1;
    if (typeof pkt.saved_count === 'number') node.savedCount = pkt.saved_count;

    node.history.push({ delta, vcap, tx: true });
    if (node.history.length > MAX_HISTORY) node.history.shift();

    if (status === 'BAHAYA') {
      state.acknowledgedDanger = false;
      playDangerBeep();
    }

    pushLog({
      time: node.lastTxTime,
      id: node.id,
      loc: node.loc,
      pitch: pitch.toFixed(2),
      roll: roll.toFixed(2),
      delta: delta.toFixed(2),
      vcap: vcap.toFixed(2),
      status,
      reason: pkt.reason || 'TILT_CHANGE',
    });

    if (id === state.selectedNodeId) {
      triggerTxAnimation(pkt.reason || 'TILT_CHANGE');
    }

    if (!fromBackend && state.backendOnline) {
      fetch('/api/telemetry', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({
          id: node.id,
          loc: node.loc,
          pitch,
          roll,
          delta,
          vcap,
          status,
          reason: pkt.reason || 'TILT_CHANGE',
          tx_count: node.txCount,
          saved_count: node.savedCount,
        }),
      }).catch(() => {});
    }

    renderAll();
  }

  let txAnimTimer = null;
  function triggerTxAnimation(reason) {
    const node = state.nodes[state.selectedNodeId];
    if (!node) return;
    node.txActive = true;
    node.mcuMode = 'ACTIVE TX';
    el.txPulseBadge.classList.add('transmitting');
    el.txPulseText.textContent = `TX AKTIF (${reason}) — Mengirim Paket!`;
    el.pipeTx.classList.add('active-pulse');
    el.pipeMcu.classList.add('active-pulse');
    el.pipeAccel.classList.add('active-pulse');
    document.querySelectorAll('.pipe-arrow').forEach((a) => a.classList.add('lit'));

    clearTimeout(txAnimTimer);
    txAnimTimer = setTimeout(() => {
      node.txActive = false;
      node.mcuMode = 'DEEP SLEEP';
      el.txPulseBadge.classList.remove('transmitting');
      el.txPulseText.textContent = 'Transmitter STANDBY (0 mA)';
      el.pipeTx.classList.remove('active-pulse');
      el.pipeMcu.classList.remove('active-pulse');
      el.pipeAccel.classList.remove('active-pulse');
      document.querySelectorAll('.pipe-arrow').forEach((a) => a.classList.remove('lit'));
      renderPipeline();
    }, 1100);
  }

  // Simulasi siklus bangun Mikrokontroler pada node aktif:
  // Meniru logika persis dari firmware ESP32:
  // 1. Harvester mengisi Superkapasitor
  // 2. Mikrokontroler bangun & baca Accelerometer
  // 3. Jika |Δ dari TX terakhir| < Deadband DAN status sama -> TIDAK TRANSMIT (Hemat Daya!)
  function runSimulationStep(forcePitch = null, forceRoll = null) {
    const node = state.nodes[state.selectedNodeId];
    if (!node) return;

    const jitterP = forcePitch !== null ? 0 : (Math.random() * 0.14 - 0.07);
    const jitterR = forceRoll  !== null ? 0 : (Math.random() * 0.14 - 0.07);
    const newPitch = Number((state.simTargetPitch + jitterP).toFixed(2));
    const newRoll  = Number((state.simTargetRoll + jitterR).toFixed(2));
    const newDelta = calcDelta(newPitch, newRoll);
    const newStatus = evalStatus(newDelta);

    // Simulasi pengisian Superkapasitor oleh Energy Harvester (maks 5.5V)
    const chargeRate = (state.simHarvesterMw / 30) * 0.045;
    let nextVcap = Math.min(5.5, node.vcap + chargeRate - 0.004);

    // Evaluasi apakah perlu transmit data (Logika Hemat Daya Maksimal)
    const dPitchLast = Math.abs(newPitch - node.lastTxPitch);
    const dRollLast  = Math.abs(newRoll - node.lastTxRoll);
    const deltaFromLastTx = Math.max(dPitchLast, dRollLast);

    const statusChanged = newStatus !== node.lastTxStatus;
    const tiltChanged   = deltaFromLastTx >= state.deadband;

    node.harvestMw = Number((state.simHarvesterMw + (Math.random() * 1.4 - 0.7)).toFixed(1));
    if (node.harvestMw < 0) node.harvestMw = 0;

    if (statusChanged || tiltChanged) {
      // Konsumsi energi saat radio TX menyala singkat
      nextVcap = Math.max(2.1, nextVcap - 0.08);
      const reason = statusChanged ? 'STATUS_CHANGE' : 'TILT_CHANGE';
      applyIncomingPacket({
        id: node.id,
        loc: node.loc,
        pitch: newPitch,
        roll: newRoll,
        delta: newDelta,
        vcap: Number(nextVcap.toFixed(2)),
        status: newStatus,
        reason,
        tx_count: node.txCount + 1,
        saved_count: node.savedCount,
      }, false);
    } else {
      // TIDAK ADA PERUBAHAN KEMIRINGAN SIGNIFIKAN -> TRANSMITTER TETAP MATI!
      node.pitch = newPitch;
      node.roll = newRoll;
      node.delta = newDelta;
      node.status = newStatus;
      node.vcap = Number(nextVcap.toFixed(2));
      node.savedCount += 1;
      node.history.push({ delta: newDelta, vcap: node.vcap, tx: false });
      if (node.history.length > MAX_HISTORY) node.history.shift();
      renderAll();
    }
  }

  // -------------------- RENDERING UI --------------------
  function getWorstGlobalStatus() {
    const list = Object.values(state.nodes);
    if (list.some((n) => n.status === 'BAHAYA')) return 'BAHAYA';
    if (list.some((n) => n.status === 'WASPADA')) return 'WASPADA';
    return 'NORMAL';
  }

  function renderBanner() {
    const worst = getWorstGlobalStatus();
    el.alertBanner.className = `alert-banner status-${worst.toLowerCase()}`;
    el.globalStatusBadge.className = `status-pill status-${worst.toLowerCase()}`;
    el.globalStatusBadge.textContent = worst;

    if (worst === 'BAHAYA') {
      const dangerNodes = Object.values(state.nodes)
        .filter((n) => n.status === 'BAHAYA')
        .map((n) => `${n.id} (${n.loc})`)
        .join(', ');
      el.globalStatusDesc.textContent = `PERINGATAN KRITIS: Deteksi obstacle / pergeseran rel signifikan di ${dangerNodes}!`;
      el.btnAck.classList.remove('hidden');
      playDangerBeep();
    } else if (worst === 'WASPADA') {
      const warnNodes = Object.values(state.nodes)
        .filter((n) => n.status === 'WASPADA')
        .map((n) => `${n.id} (${n.loc})`)
        .join(', ');
      el.globalStatusDesc.textContent = `PERHATIAN: Pergeseran kemiringan awal terdeteksi pada ${warnNodes}.`;
      el.btnAck.classList.add('hidden');
    } else {
      el.globalStatusDesc.textContent = 'Jalur rel aman & stabil. Transmitter dalam mode hemat daya (Sleep).';
      el.btnAck.classList.add('hidden');
    }
  }

  function renderPipeline() {
    const node = state.nodes[state.selectedNodeId];
    if (!node) return;

    const capPct = Math.max(0, Math.min(100, Math.round(((node.vcap - 2.0) / 3.5) * 100)));
    el.valHarvestPower.textContent = node.harvestMw.toFixed(1);
    el.subHarvester.textContent = node.harvestMw > 2 ? 'Panen getaran rel aktif' : 'Getaran minimal (standby)';

    el.valVcap.textContent = node.vcap.toFixed(2);
    el.capBarFill.style.width = `${capPct}%`;
    el.subSupercap.textContent = node.vcap >= 2.6
      ? `Kapasitas ${capPct}% (Siap TX)`
      : `Kapasitas ${capPct}% (Mengisi daya...)`;

    el.valMcuMode.textContent = node.mcuMode;
    el.subMcu.textContent = node.txActive
      ? 'Mengevaluasi sudut & memicu TX'
      : 'Deep Sleep (~10 µA), bangun via INT';

    el.valDeltaTilt.textContent = node.delta.toFixed(2);
    el.subAccel.textContent = `Pitch: ${node.pitch.toFixed(2)}° | Roll: ${node.roll.toFixed(2)}°`;

    el.valTxState.textContent = node.txActive ? 'TX ON' : 'OFF (0 mA)';
    el.subTx.textContent = `Terkirim hanya jika Δ ≥ ${state.deadband.toFixed(2)}°`;
  }

  function renderNodeList() {
    el.nodeCards.innerHTML = '';
    Object.values(state.nodes).forEach((node) => {
      const div = document.createElement('div');
      div.className = `node-item ${node.id === state.selectedNodeId ? 'selected' : ''}`;
      div.innerHTML = `
        <div class="node-item-top">
          <span class="node-id">${node.id}</span>
          <span class="status-pill status-${node.status.toLowerCase()}">${node.status}</span>
        </div>
        <div class="node-loc">${node.loc}</div>
        <div class="node-metrics">
          <span>Δ: <strong>${node.delta.toFixed(2)}°</strong></span>
          <span>Vcap: <strong>${node.vcap.toFixed(2)}V</strong></span>
          <span>TX: <strong>${node.txCount}</strong></span>
        </div>
      `;
      div.addEventListener('click', () => {
        state.selectedNodeId = node.id;
        state.simTargetPitch = node.pitch;
        state.simTargetRoll = node.roll;
        syncSlidersFromState();
        renderAll();
      });
      el.nodeCards.appendChild(div);
    });
  }

  function renderKpis() {
    const all = Object.values(state.nodes);
    const totalTx = all.reduce((s, n) => s + n.txCount, 0);
    const totalSaved = all.reduce((s, n) => s + n.savedCount, 0);
    const totalCycles = totalTx + totalSaved;
    const pct = totalCycles > 0 ? ((totalSaved / totalCycles) * 100).toFixed(1) : '0.0';

    el.kpiTotalCycles.textContent = totalCycles;
    el.kpiTxSent.textContent = totalTx;
    el.kpiTxSaved.textContent = totalSaved;
    el.kpiPowerSavedPct.textContent = `${pct}%`;
  }

  function renderGauge() {
    const node = state.nodes[state.selectedNodeId];
    if (!node) return;
    el.selectedNodeTitle.textContent = `${node.id} (${node.loc})`;
    el.nodeStatusPill.className = `status-pill status-${node.status.toLowerCase()}`;
    el.nodeStatusPill.textContent = node.status;

    const visualAngle = Math.max(-25, Math.min(25, node.pitch * 2.2));
    el.railAssembly.setAttribute('transform', `rotate(${visualAngle.toFixed(1)} 180 175)`);
    el.obstacleMarker.setAttribute('opacity', node.status === 'BAHAYA' ? '1' : '0');
    el.svgAngleText.textContent = `Δ ${node.delta.toFixed(2)}°`;

    el.detailPitch.textContent = `${node.pitch.toFixed(2)}°`;
    el.detailRoll.textContent = `${node.roll.toFixed(2)}°`;
    el.detailDelta.textContent = `${node.delta.toFixed(2)}°`;
    el.detailLastTx.textContent = node.lastTxTime;
  }

  function renderCharts() {
    const node = state.nodes[state.selectedNodeId];
    if (!node) return;
    drawTiltChart(node.history);
    drawVcapChart(node.history);
  }

  function drawTiltChart(history) {
    const canvas = el.tiltChart;
    const ctx = canvas.getContext('2d');
    const w = canvas.width;
    const h = canvas.height;
    ctx.clearRect(0, 0, w, h);

    const maxDeg = 10;
    const padL = 36, padR = 14, padT = 10, padB = 20;
    const plotW = w - padL - padR;
    const plotH = h - padT - padB;
    const yOf = (deg) => padT + plotH - (Math.min(maxDeg, Math.max(0, deg)) / maxDeg) * plotH;

    // Zona Bahaya (>= 5 deg)
    ctx.fillStyle = 'rgba(239, 68, 68, 0.10)';
    ctx.fillRect(padL, padT, plotW, yOf(THRESHOLD_BAHAYA) - padT);
    // Zona Waspada (2 - 5 deg)
    ctx.fillStyle = 'rgba(245, 158, 11, 0.09)';
    ctx.fillRect(padL, yOf(THRESHOLD_BAHAYA), plotW, yOf(THRESHOLD_WASPADA) - yOf(THRESHOLD_BAHAYA));

    // Garis ambang batas
    drawHLine(ctx, padL, padL + plotW, yOf(THRESHOLD_BAHAYA), '#ef4444', '5° Bahaya');
    drawHLine(ctx, padL, padL + plotW, yOf(THRESHOLD_WASPADA), '#f59e0b', '2° Waspada');
    drawHLine(ctx, padL, padL + plotW, yOf(0), '#334155', '0°');

    if (history.length < 2) return;

    ctx.beginPath();
    ctx.strokeStyle = '#38bdf8';
    ctx.lineWidth = 2.2;
    history.forEach((pt, idx) => {
      const x = padL + (idx / (MAX_HISTORY - 1)) * plotW;
      const y = yOf(pt.delta);
      if (idx === 0) ctx.moveTo(x, y);
      else ctx.lineTo(x, y);
    });
    ctx.stroke();

    // Titik TX aktual
    history.forEach((pt, idx) => {
      if (!pt.tx) return;
      const x = padL + (idx / (MAX_HISTORY - 1)) * plotW;
      const y = yOf(pt.delta);
      ctx.beginPath();
      ctx.arc(x, y, 4.5, 0, Math.PI * 2);
      ctx.fillStyle = pt.delta >= THRESHOLD_BAHAYA ? '#ef4444' : pt.delta >= THRESHOLD_WASPADA ? '#f59e0b' : '#38bdf8';
      ctx.fill();
      ctx.strokeStyle = '#fff';
      ctx.lineWidth = 1.2;
      ctx.stroke();
    });
  }

  function drawVcapChart(history) {
    const canvas = el.vcapChart;
    const ctx = canvas.getContext('2d');
    const w = canvas.width;
    const h = canvas.height;
    ctx.clearRect(0, 0, w, h);

    const minV = 2.0, maxV = 5.5;
    const padL = 36, padR = 14, padT = 10, padB = 18;
    const plotW = w - padL - padR;
    const plotH = h - padT - padB;
    const yOf = (v) => padT + plotH - ((Math.min(maxV, Math.max(minV, v)) - minV) / (maxV - minV)) * plotH;

    drawHLine(ctx, padL, padL + plotW, yOf(5.0), '#334155', '5.0V');
    drawHLine(ctx, padL, padL + plotW, yOf(2.6), '#f59e0b', '2.6V Min TX');

    if (history.length < 2) return;
    ctx.beginPath();
    ctx.strokeStyle = '#10b981';
    ctx.lineWidth = 2.2;
    history.forEach((pt, idx) => {
      const x = padL + (idx / (MAX_HISTORY - 1)) * plotW;
      const y = yOf(pt.vcap);
      if (idx === 0) ctx.moveTo(x, y);
      else ctx.lineTo(x, y);
    });
    ctx.stroke();
  }

  function drawHLine(ctx, x1, x2, y, color, label) {
    ctx.save();
    ctx.strokeStyle = color;
    ctx.setLineDash([4, 4]);
    ctx.lineWidth = 1;
    ctx.beginPath();
    ctx.moveTo(x1, y);
    ctx.lineTo(x2, y);
    ctx.stroke();
    ctx.fillStyle = '#94a3b8';
    ctx.font = '10px Segoe UI, sans-serif';
    ctx.fillText(label, 4, y + 3);
    ctx.restore();
  }

  function renderLogs() {
    el.logTableBody.innerHTML = '';
    if (state.logs.length === 0) {
      el.logTableBody.innerHTML = `<tr><td colspan="8" style="text-align:center;color:#94a3b8;">Belum ada transmisi baru. Ubah kemiringan di simulator atau kirim data dari mikrokontroler.</td></tr>`;
      return;
    }
    state.logs.forEach((row) => {
      const tr = document.createElement('tr');
      tr.innerHTML = `
        <td>${row.time}</td>
        <td><strong>${row.id}</strong></td>
        <td>${row.loc}</td>
        <td>${row.pitch}° / ${row.roll}°</td>
        <td><strong>${row.delta}°</strong></td>
        <td>${row.vcap} V</td>
        <td><span class="status-pill status-${row.status.toLowerCase()}">${row.status}</span></td>
        <td><span class="reason-tag">${row.reason}</span></td>
      `;
      el.logTableBody.appendChild(tr);
    });
  }

  function renderAll() {
    renderBanner();
    renderPipeline();
    renderNodeList();
    renderKpis();
    renderGauge();
    renderCharts();
    renderLogs();
  }

  // -------------------- KONEKSI KE BACKEND SERVER --------------------
  async function connectBackend() {
    if (window.location.protocol === 'file:') return;
    try {
      const res = await fetch('/api/state');
      if (!res.ok) return;
      const data = await res.json();
      state.backendOnline = true;
      el.connBadge.classList.remove('offline');
      el.connBadge.classList.add('online');
      el.connText.textContent = 'Terhubung ke Server IoT';

      if (data.nodes && Object.keys(data.nodes).length > 0) {
        Object.entries(data.nodes).forEach(([k, v]) => {
          state.nodes[k] = {
            ...createDefaultNode(k, v.loc || 'Sektor Rel', v.vcap || 4.2, v.pitch || 0, v.roll || 0),
            ...v,
            history: v.history || createDefaultNode(k, v.loc, v.vcap, v.pitch, v.roll).history,
          };
        });
      }
      if (Array.isArray(data.logs)) {
        state.logs = data.logs;
      }
      renderAll();

      // Buka Server-Sent Events untuk real-time push dari ESP32 / Gateway
      const sse = new EventSource('/api/stream');
      sse.onmessage = (ev) => {
        try {
          const pkt = JSON.parse(ev.data);
          applyIncomingPacket(pkt, true);
        } catch (_) {}
      };
      sse.onerror = () => {
        el.connBadge.classList.remove('online');
        el.connBadge.classList.add('offline');
        el.connText.textContent = 'Reconnecting Server...';
      };
    } catch (_) {
      state.backendOnline = false;
    }
  }

  // -------------------- EVENT HANDLERS --------------------
  function syncSlidersFromState() {
    el.simPitchSlider.value = state.simTargetPitch;
    el.simRollSlider.value = state.simTargetRoll;
    el.simPitchVal.textContent = `${Number(state.simTargetPitch).toFixed(2)}°`;
    el.simRollVal.textContent = `${Number(state.simTargetRoll).toFixed(2)}°`;
  }

  el.simPitchSlider.addEventListener('input', (e) => {
    state.simTargetPitch = parseFloat(e.target.value);
    el.simPitchVal.textContent = `${state.simTargetPitch.toFixed(2)}°`;
    runSimulationStep(state.simTargetPitch, state.simTargetRoll);
  });

  el.simRollSlider.addEventListener('input', (e) => {
    state.simTargetRoll = parseFloat(e.target.value);
    el.simRollVal.textContent = `${state.simTargetRoll.toFixed(2)}°`;
    runSimulationStep(state.simTargetPitch, state.simTargetRoll);
  });

  el.simVibSlider.addEventListener('input', (e) => {
    state.simHarvesterMw = parseInt(e.target.value, 10);
    const label = state.simHarvesterMw < 6 ? 'Rendah' : state.simHarvesterMw < 18 ? 'Sedang' : 'Tinggi';
    el.simVibVal.textContent = `${label} (${state.simHarvesterMw} mW)`;
  });

  el.simDeadbandSlider.addEventListener('input', (e) => {
    state.deadband = parseFloat(e.target.value);
    el.simDeadbandVal.textContent = `${state.deadband.toFixed(2)}°`;
    renderPipeline();
  });

  document.querySelectorAll('.btn-preset[data-pitch]').forEach((btn) => {
    btn.addEventListener('click', () => {
      state.simTargetPitch = parseFloat(btn.dataset.pitch);
      state.simTargetRoll = parseFloat(btn.dataset.roll);
      state.simHarvesterMw = parseInt(btn.dataset.vib, 10);
      el.simVibSlider.value = state.simHarvesterMw;
      el.simVibSlider.dispatchEvent(new Event('input'));
      syncSlidersFromState();
      runSimulationStep(state.simTargetPitch, state.simTargetRoll);
    });
  });

  el.btnResetBaseline.addEventListener('click', () => {
    state.simTargetPitch = 0.0;
    state.simTargetRoll = 0.0;
    syncSlidersFromState();
    runSimulationStep(0, 0);
  });

  el.btnSound.addEventListener('click', () => {
    state.soundEnabled = !state.soundEnabled;
    el.soundState.textContent = state.soundEnabled ? 'ON' : 'OFF';
  });

  el.btnAck.addEventListener('click', () => {
    state.acknowledgedDanger = true;
    el.btnAck.classList.add('hidden');
  });

  el.btnClearLogs.addEventListener('click', () => {
    state.logs = [];
    renderLogs();
  });

  el.btnExportCsv.addEventListener('click', () => {
    const header = 'Waktu,Node_ID,Lokasi,Pitch,Roll,Deviasi_Delta,V_Supercap,Status,Alasan_TX\n';
    const rows = state.logs
      .map((r) => `"${r.time}","${r.id}","${r.loc}",${r.pitch},${r.roll},${r.delta},${r.vcap},"${r.status}","${r.reason}"`)
      .join('\n');
    const blob = new Blob([header + rows], { type: 'text/csv;charset=utf-8;' });
    const url = URL.createObjectURL(blob);
    const a = document.createElement('a');
    a.href = url;
    a.download = `railsafe_telemetry_${new Date().toISOString().slice(0, 10)}.csv`;
    a.click();
    URL.revokeObjectURL(url);
  });

  // Jam real-time
  setInterval(() => {
    el.liveClock.textContent = `${new Date().toLocaleTimeString('id-ID')} WIB`;
  }, 1000);

  // Siklus simulasi sensor periodik (jika checkbox aktif)
  setInterval(() => {
    if (el.simAutoTick.checked) {
      runSimulationStep();
    }
  }, 2200);

  // Inisialisasi awal
  pushLog({
    time: new Date().toLocaleTimeString('id-ID'),
    id: 'RAIL-NODE-01',
    loc: 'KM 12+400 Sektor A',
    pitch: '0.10',
    roll: '-0.11',
    delta: '0.15',
    vcap: '4.35',
    status: 'NORMAL',
    reason: 'BOOT_INIT',
  });
  syncSlidersFromState();
  renderAll();
  connectBackend();
})();
