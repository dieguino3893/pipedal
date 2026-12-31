// PedalPi: modal afinador (FS2+FS3 mutea y enfoca el tuner).
// Se muestra cuando el control MUTE del plugin tuner vale 1.
// Datos en vivo por WebSocket de PiPedal: monitorPort FREQ del tuner.
(function () {
  if (window.__ppTunerModal) return;
  window.__ppTunerModal = true;

  var NOTES = ['C', 'C#', 'D', 'E\u266d', 'E', 'F', 'F#', 'G', 'A\u266d', 'A', 'B\u266d', 'B'];

  var overlay = document.createElement('div');
  overlay.id = 'pp-tuner-modal';
  overlay.style.cssText =
    'position:fixed;inset:0;z-index:99999;display:none;pointer-events:none;' +
    'background:rgba(10,10,12,0.88);color:#eee;font-family:Arial,sans-serif;' +
    'flex-direction:column;align-items:center;justify-content:center;gap:10px';
  overlay.innerHTML =
    '<div id="pp-tuner-note" style="font-size:110px;font-weight:700;line-height:1;text-align:center">--</div>' +
    '<div style="display:flex;align-items:center;gap:6px;width:min(80vw,520px)">' +
    '<span style="font-size:22px;color:#999">b</span>' +
    '<div style="position:relative;flex:1;height:14px;background:#333;border-radius:7px">' +
    '<div style="position:absolute;left:50%;top:-4px;width:2px;height:22px;background:#888"></div>' +
    '<div id="pp-tuner-marker" style="position:absolute;top:-4px;width:6px;height:22px;margin-left:-3px;border-radius:3px;background:#e33"></div>' +
    '</div>' +
    '<span style="font-size:22px;color:#999">#</span>' +
    '</div>' +
    '<div id="pp-tuner-cents" style="font-size:28px">-- cents</div>' +
    '<div id="pp-tuner-hz" style="font-size:20px;color:#aaa">-- Hz</div>' +
    '<div style="font-size:15px;color:#777;margin-top:14px">FS2+FS3 para salir</div>';
  document.body.appendChild(overlay);

  var elNote = overlay.querySelector('#pp-tuner-note');
  var elMarker = overlay.querySelector('#pp-tuner-marker');
  var elCents = overlay.querySelector('#pp-tuner-cents');
  var elHz = overlay.querySelector('#pp-tuner-hz');

  var ws = null;
  var nextId = 1;
  var pending = {};
  var tunerId = -1;
  var subscriptionHandle = null;
  var refFreq = 440;
  var lastFreq = -1;

  function show(on) {
    overlay.style.display = on ? 'flex' : 'none';
    if (!on) {
      lastFreq = -1;
      elNote.textContent = '--';
      elCents.textContent = '-- cents';
      elHz.textContent = '-- Hz';
    }
  }

  function send(msg, arg) {
    var frame = [{ message: msg }];
    if (arg !== undefined) frame.push(arg);
    ws.send(JSON.stringify(frame));
  }

  function request(msg, arg) {
    return new Promise(function (resolve) {
      var id = nextId++;
      pending[id] = resolve;
      var frame = [{ message: msg, replyTo: id }];
      if (arg !== undefined) frame.push(arg);
      ws.send(JSON.stringify(frame));
    });
  }

  function findTuner(board) {
    var items = (board && board.items) || [];
    for (var i = 0; i < items.length; i++) {
      var it = items[i];
      var uri = (it.uri || '').toLowerCase();
      var name = (it.pluginName || '').toLowerCase();
      if (uri.indexOf('tuner') >= 0 || name.indexOf('tuner') >= 0) return it;
    }
    return null;
  }

  function controlValue(item, key) {
    var controls = (item && item.controlValues) || [];
    for (var i = 0; i < controls.length; i++) {
      if (controls[i].key === key) return controls[i].value;
    }
    return 0;
  }

  function subscribe() {
    if (tunerId < 0) return;
    request('monitorPort', { instanceId: tunerId, key: 'FREQ', updateRate: 1 / 30 }).then(function (handle) {
      subscriptionHandle = handle;
    });
  }

  function applyBoard(board) {
    var tuner = findTuner(board);
    if (!tuner) {
      tunerId = -1;
      show(false);
      return;
    }
    if (tuner.instanceId !== tunerId) {
      tunerId = tuner.instanceId;
      subscriptionHandle = null;
      subscribe();
    }
    var ref = controlValue(tuner, 'REFFREQ');
    if (ref >= 425 && ref <= 455) refFreq = ref;
    show(controlValue(tuner, 'MUTE') == 1);
  }

  function renderFreq(midi) {
    lastFreq = midi;
    if (midi === null || midi === undefined || midi < 0) {
      elNote.textContent = '--';
      elCents.textContent = '-- cents';
      elHz.textContent = '-- Hz';
      elMarker.style.left = '50%';
      elMarker.style.background = '#e33';
      return;
    }
    var hz = refFreq * Math.pow(2, (midi - 69) / 12);
    var midiFloat = midi;
    var rounded = Math.round(midiFloat);
    var cents = Math.round((midiFloat - rounded) * 100);
    var octave = Math.floor(rounded / 12) - 1;
    var idx = ((rounded % 12) + 12) % 12;
    elNote.textContent = NOTES[idx] + octave;
    elCents.textContent = (cents > 0 ? '+' : '' ) + cents + ' cents';
    elHz.textContent = hz.toFixed(1) + ' Hz';
    var clamped = Math.max(-50, Math.min(50, cents));
    elMarker.style.left = (50 + clamped) + '%';
    elMarker.style.background = Math.abs(cents) <= 5 ? '#2e2' : (cents < 0 ? '#fa3' : '#e33');
  }

  function connect() {
    var url = 'ws://' + location.host + '/pipedal';
    ws = new WebSocket(url);
    ws.onopen = function () {
      request('hello').then(function () {
        request('currentPedalboard').then(function (board) {
          if (board) applyBoard(board);
        });
      });
    };
    ws.onmessage = function (ev) {
      var data;
      try { data = JSON.parse(ev.data); } catch (e) { return; }
      if (!data || !data[0]) return;
      var head = data[0];
      var payload = data[1];
      if (head.replyTo !== undefined) {
        ws.send(JSON.stringify([{ reply: head.replyTo, message: head.message }, true]));
      }
      if (head.reply !== undefined && pending[head.reply]) {
        var resolve = pending[head.reply];
        delete pending[head.reply];
        resolve(payload);
        return;
      }
      if (head.message === 'onPedalboardChanged' && payload && payload.pedalboard) {
        applyBoard(payload.pedalboard);
      } else if (head.message === 'onMonitorPortOutput' && payload) {
        if (subscriptionHandle !== null && payload.subscriptionHandle === subscriptionHandle) {
          renderFreq(payload.value);
        }
      }
    };
    ws.onclose = function () {
      subscriptionHandle = null;
      tunerId = -1;
      show(false);
      setTimeout(connect, 2000);
    };
  }

  connect();
})();

// Aviso "Pedal conectado": consulta el estado del puente (puerto 5006)
// y muestra una notificacion en la interfaz al conectar el footswitch.
(function () {
  var toast = document.createElement('div');
  toast.id = 'pp-pedal-toast';
  toast.textContent = '\uD83C\uDFB8 Pedal conectado';
  toast.style.cssText =
    'position:fixed;top:14px;left:50%;transform:translateX(-50%) translateY(-16px);' +
    'z-index:100000;opacity:0;pointer-events:none;transition:all .35s ease;' +
    'background:#1e7d32;color:#fff;font-family:Arial,sans-serif;font-size:17px;font-weight:600;' +
    'padding:10px 22px;border-radius:24px;box-shadow:0 4px 16px rgba(0,0,0,.45)';
  document.body.appendChild(toast);

  var wasConnected = null;
  var hideTimer = null;

  function showToast() {
    toast.style.opacity = '1';
    toast.style.transform = 'translateX(-50%) translateY(0)';
    clearTimeout(hideTimer);
    hideTimer = setTimeout(function () {
      toast.style.opacity = '0';
      toast.style.transform = 'translateX(-50%) translateY(-16px)';
    }, 4000);
  }

  function poll() {
    fetch('http://' + location.hostname + ':5006/state')
      .then(function (r) { return r.json(); })
      .then(function (state) {
        if (state.connected && wasConnected !== true) showToast();
        wasConnected = !!state.connected;
      })
      .catch(function () { wasConnected = false; });
  }

  poll();
  setInterval(poll, 3000);
})();
