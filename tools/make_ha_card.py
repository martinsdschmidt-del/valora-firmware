#!/usr/bin/env python3
"""Baut ha/valora-app-card.js: die Valora-App als Home-Assistant-Karte.

Die Karte enthält app/index.html (gzip + base64) und zeigt sie in einem iframe.
Alle Anfragen der App laufen über MQTT (valora/<id>/api/<pfad> → valora/<id>/resp),
dadurch funktioniert die Karte auch unterwegs. Aufruf nach jeder App-Änderung:

    python3 tools/make_ha_card.py
"""
import base64, gzip, pathlib, re

ROOT = pathlib.Path(__file__).resolve().parent.parent
html = (ROOT / "app/index.html").read_text(encoding="utf-8")
fw = re.search(r'FW_VERSION\s+"([^"]+)"', (ROOT / "firmware/valora/config.h").read_text()).group(1)
b64 = base64.b64encode(gzip.compress(html.encode("utf-8"), 9, mtime=0)).decode()

JS = r"""/* Valora App-Karte __VER__ – type: custom:valora-app-card
 * Die Valora-App (identisch mit http://valora.local) direkt in Home Assistant.
 * Spricht über MQTT mit dem Gerät, funktioniert daher auch unterwegs.
 * Erzeugt mit tools/make_ha_card.py aus dem Repo valora-firmware – nicht von Hand ändern.
 * Optionen: entity (eine Valora-Entität, Standard switch.valora_duft) oder device (z. B. valora_2c00c2),
 *            height (CSS, Standard: ganze Höhe)
 */
(() => {
let appHtml = null;
async function loadApp() {
  if (appHtml) return appHtml;
  // Die App liegt in zwei eigenen Ressourcen (valora-app-part1/2.js), weil HA eingebettete Ressourcen auf ~128 KB begrenzt
  for (let i = 0; i < 200 && !(window.__valoraAppParts && window.__valoraAppParts[1] && window.__valoraAppParts[2]); i++) await new Promise(r => setTimeout(r, 100));
  const p = window.__valoraAppParts || {};
  if (!p[1] || !p[2] || p.v !== "__VER__") throw Error("parts");
  const bin = Uint8Array.from(atob(p[1] + p[2]), c => c.charCodeAt(0));
  const stream = new Blob([bin]).stream().pipeThrough(new DecompressionStream("gzip"));
  appHtml = await new Response(stream).text();
  return appHtml;
}
window.__valoraBridges = window.__valoraBridges || {};

class ValoraAppCard extends HTMLElement {
  setConfig(c) { this._cfg = { entity: "switch.valora_duft", ...c }; }
  getCardSize() { return 12; }
  getGridOptions() { return { columns: "full", rows: "auto" }; }
  set hass(h) {
    this._hass = h;
    if (!this._built) { this._built = true; this._build(); }
  }
  _deviceId() {
    if (this._cfg.device) return this._cfg.device;
    const h = this._hass, e = h.entities && h.entities[this._cfg.entity];
    const d = e && h.devices && h.devices[e.device_id];
    const id = d && (d.identifiers || []).find(x => x[0] === "mqtt" && /^valora_/.test(x[1]));
    if (id) return id[1];
    // Rückfall: irgendein Gerät mit Valora-Kennung
    for (const dev of Object.values(h.devices || {})) {
      const x = (dev.identifiers || []).find(x => x[0] === "mqtt" && /^valora_[0-9a-f]{6}$/i.test(x[1]));
      if (x) return x[1];
    }
    return null;
  }
  async _build() {
    const root = this.attachShadow({ mode: "open" });
    root.innerHTML = `<style>
      :host{display:block}
      .wrap{position:relative;height:${this._cfg.height || "calc(100dvh - var(--header-height, 56px) - 8px)"};min-height:560px;border-radius:var(--ha-card-border-radius,12px);overflow:hidden;background:#0d0b0a}
      iframe{border:0;width:100%;height:100%;display:block;background:#0d0b0a}
      .msg{position:absolute;inset:0;display:flex;align-items:center;justify-content:center;text-align:center;padding:24px;color:#f3e9dc;font:15px/1.4 system-ui,sans-serif;background:#0d0b0a}
      .msg[hidden]{display:none}
    </style><div class="wrap"><iframe title="Valora"></iframe><div class="msg">Valora wird geladen …</div></div>`;
    const frame = root.querySelector("iframe"), msg = root.querySelector(".msg");
    const say = t => { msg.textContent = t; msg.hidden = !t; };
    const dev = this._deviceId();
    if (!dev) return say("Keine Valora gefunden. Ist sie per MQTT in Home Assistant eingebunden?");
    const base = "valora/" + dev, pending = new Map();
    try {
      this._unsub = await this._hass.connection.subscribeMessage(m => {
        let d; try { d = JSON.parse(m.payload); } catch (e) { return; }
        const p = pending.get(d.id); if (p) { pending.delete(d.id); clearTimeout(p.t); p.res(d); }
      }, { type: "mqtt/subscribe", topic: base + "/resp" });
    } catch (e) {
      return say("Diese Karte braucht einen Home-Assistant-Benutzer mit Administratorrechten (MQTT-Zugriff).");
    }
    const key = "b" + Math.random().toString(36).slice(2);
    let answered = false;
    window.__valoraBridges[key] = (path, params) => new Promise(res => {
      const id = Math.random().toString(36).slice(2, 10);
      const t = setTimeout(() => { pending.delete(id); res(null); }, 6000);
      pending.set(id, { res: d => { if (!answered) { answered = true; say(""); } res(d); }, t });
      const body = params ? new URLSearchParams(Object.entries(params).map(([k, v]) => [k, String(v)])).toString() : "";
      this._hass.callService("mqtt", "publish", { topic: base + "/api/" + path, payload: id + "\n" + body })
        .catch(() => { clearTimeout(t); pending.delete(id); res(null); });
    });
    setTimeout(() => { if (!answered) say("Valora antwortet nicht. Ist sie eingeschaltet und mit MQTT verbunden? (Firmware ab 0.6.4 nötig)"); }, 9000);
    let html;
    try { html = await loadApp(); } catch (e) { return say("App-Teile fehlen oder passen nicht zur Karte (valora-app-part1/2). Bitte Ressourcen prüfen und die Seite neu laden."); }
    const inject = `<script>window.valoraBridge=(p,q)=>parent.__valoraBridges[${JSON.stringify(key)}](p,q);<\/script>`;
    frame.srcdoc = html.replace("<head>", "<head>" + inject);
    this._key = key;
  }
  disconnectedCallback() { /* Karte bleibt im Cache von HA – Verbindung bleibt bestehen */ }
}
if (!customElements.get("valora-app-card")) customElements.define("valora-app-card", ValoraAppCard);
window.customCards = window.customCards || [];
if (!window.customCards.some(c => c.type === "valora-app-card"))
  window.customCards.push({ type: "valora-app-card", name: "Valora App", description: "Die Valora-App direkt im Dashboard (über MQTT)." });
})();
"""
(ROOT / "ha").mkdir(exist_ok=True)
half = (len(b64) + 1) // 2
for i, chunk in ((1, b64[:half]), (2, b64[half:])):
    part = ROOT / f"ha/valora-app-part{i}.js"
    part.write_text(f"/* Valora App {fw} – Teil {i}/2 für custom:valora-app-card (erzeugt mit tools/make_ha_card.py) */\n"
                    f"(window.__valoraAppParts=window.__valoraAppParts||{{}}).v={fw!r};window.__valoraAppParts[{i}]={chunk!r};\n", encoding="utf-8")
    print(part, part.stat().st_size, "Bytes")
out = ROOT / "ha/valora-app-card.js"
out.write_text(JS.replace("__VER__", fw), encoding="utf-8")
print(out, out.stat().st_size, "Bytes")
