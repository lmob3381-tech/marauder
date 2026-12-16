#include "WebControl.h"

#ifdef MARAUDER_WEB_CONTROL

#include "CommandLine.h"
#include "EvilPortal.h"
#include "ReconMission.h"
#include <ArduinoJson.h>
#include <ESPAsyncWebServer.h>
#include <WiFi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

extern AsyncWebServer server;      // Defined by EvilPortal.cpp (shared port 80).
extern CommandLine cli_obj;
extern ReconMission recon_obj;

namespace {

constexpr const char* kControlSsid = "ajaib";
constexpr const char* kControlPassword = "ajaib123";
const IPAddress kControlIp(192, 168, 4, 1);
constexpr uint8_t kBootPin = 0;
constexpr uint8_t kLedPin = 2;
constexpr size_t kMaxCommandLength = 240;

SemaphoreHandle_t web_mutex = nullptr;

struct MutexGuard {
  bool locked = false;
  explicit MutexGuard(TickType_t timeout = pdMS_TO_TICKS(500)) {
    if (web_mutex) locked = xSemaphoreTakeRecursive(web_mutex, timeout) == pdTRUE;
  }
  ~MutexGuard() {
    if (locked) xSemaphoreGiveRecursive(web_mutex);
  }
};

String webMacToString(const uint8_t mac[6]) {
  char buf[18];
  snprintf(buf, sizeof(buf), "%02X:%02X:%02X:%02X:%02X:%02X",
           mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
  return String(buf);
}

String firstToken(const String& command) {
  String c = command;
  c.trim();
  int sp = c.indexOf(' ');
  String tok = sp >= 0 ? c.substring(0, sp) : c;
  tok.toLowerCase();
  return tok;
}

String secondToken(const String& command) {
  String c = command;
  c.trim();
  int sp = c.indexOf(' ');
  if (sp < 0) return "";
  String rest = c.substring(sp + 1);
  rest.trim();
  int sp2 = rest.indexOf(' ');
  String tok = sp2 >= 0 ? rest.substring(0, sp2) : rest;
  tok.toLowerCase();
  return tok;
}

// Split a chained command ("join ...; pingscan") on ';' outside quotes.
int splitSegments(const String& command, String segments[], int max_segments) {
  int count = 0;
  bool in_quote = false;
  String cur;
  for (size_t i = 0; i < command.length(); i++) {
    char ch = command.charAt(i);
    if (ch == '"') in_quote = !in_quote;
    if (ch == ';' && !in_quote) {
      cur.trim();
      if (cur.length() && count < max_segments) segments[count++] = cur;
      cur = "";
    } else {
      cur += ch;
    }
  }
  cur.trim();
  if (cur.length() && count < max_segments) segments[count++] = cur;
  return count;
}

bool isInstantSegment(const String& segment) {
  const String tok = firstToken(segment);
  static const char* instant[] = {
    "help", "list", "info", "select", "ssid", "settings", "channel",
    "clearlist", "save", "load", "add", "led", "brightness", "geofence",
    "ls", "protocolinfo", "randapmac", "randstamac", "cloneapmac",
    "clonestamac", "stopscan"
  };
  for (const char* name : instant) {
    if (tok == name) return true;
  }
  if (tok == "recon") {
    const String sub = secondToken(segment);
    return sub == "" || sub == "status" || sub == "stop";
  }
  if (tok == "evilportal") {
    // Only configuration sub-commands are instant; "start" uses the radio.
    return segment.indexOf("start") < 0;
  }
  if (tok == "csimotion") {
    return secondToken(segment) == "status";
  }
  return false;
}

bool commandNeedsRadio(const String& command) {
  String segments[4];
  const int n = splitSegments(command, segments, 4);
  for (int i = 0; i < n; i++) {
    if (!isInstantSegment(segments[i])) return true;
  }
  return false;
}

void sendJson(AsyncWebServerRequest* request, int code, const String& body) {
  AsyncWebServerResponse* response =
      request->beginResponse(code, "application/json", body);
  response->addHeader("Cache-Control", "no-store");
  request->send(response);
}

String jsonMessage(bool ok, const String& message) {
  DynamicJsonDocument doc(512);
  doc["ok"] = ok;
  doc["message"] = message;
  String out;
  serializeJson(doc, out);
  return out;
}

const char kIndexHtml[] PROGMEM = R"HTML(<!doctype html>
<html lang="id"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Marauder Web Control</title>
<style>
:root{color-scheme:dark}*{box-sizing:border-box}
body{margin:0;font-family:system-ui,-apple-system,Segoe UI,Roboto,sans-serif;background:#0b1020;color:#e8ecf8}
header{position:sticky;top:0;background:#111936;padding:14px 16px;border-bottom:1px solid #26315e;z-index:5}
h1{font-size:20px;margin:0} .sub{color:#9fb0dd;font-size:13px;margin-top:3px}
main{max-width:980px;margin:0 auto;padding:14px}
.card{background:#131c3a;border:1px solid #26315e;border-radius:14px;padding:14px;margin:0 0 14px}
.card h2{font-size:16px;margin:0 0 10px}.warn{background:#3a2a12;border-color:#8a6420;color:#ffe1a8}
.grid{display:grid;grid-template-columns:repeat(auto-fill,minmax(210px,1fr));gap:10px}
.tool{background:#0e1730;border:1px solid #26315e;border-radius:12px;padding:10px}
.tool b{display:block;font-size:14px}.tool code{color:#8fd3ff;font-size:12px;word-break:break-all}
.tool p{color:#9fb0dd;font-size:12px;margin:6px 0;min-height:28px}
.row{display:flex;gap:8px;align-items:center;flex-wrap:wrap}
input,select,button{font:inherit;border-radius:9px;border:1px solid #34457e;background:#0b1020;color:#e8ecf8;padding:9px}
input[type=number]{width:84px}input[type=text]{flex:1;min-width:180px}
button{background:#2456d6;border-color:#2456d6;font-weight:600;cursor:pointer}
button.secondary{background:#1a2750}button.danger{background:#b3261e;border-color:#b3261e}
button:disabled{opacity:.45}
table{width:100%;border-collapse:collapse;font-size:13px}
th,td{text-align:left;padding:6px 4px;border-bottom:1px solid #22305c;vertical-align:top}
.mono{font-family:ui-monospace,Menlo,monospace;font-size:12px}
.pill{display:inline-block;padding:2px 8px;border-radius:99px;background:#1a2750;font-size:12px}
pre{white-space:pre-wrap;word-break:break-word;background:#0b1020;border-radius:10px;padding:10px;max-height:240px;overflow:auto;font-size:12px}
.tabs{display:flex;gap:6px;flex-wrap:wrap;margin-bottom:10px}.tabs button{background:#1a2750}.tabs button.on{background:#2456d6}
small{color:#9fb0dd}
</style></head><body>
<header><h1>Marauder Web Control</h1><div class="sub" id="statusline">Memuat status…</div></header>
<main>
<section class="card warn"><b>Cara kerja satu radio:</b> saat tool radio dijalankan, Wi-Fi kontrol <b>ajaib</b> mati selama timer (detik). Setelah timer habis, tool otomatis berhenti dan Wi-Fi <b>ajaib</b> hidup lagi di <span class="mono">192.168.4.1</span>. Sambungkan ulang HP ke Wi-Fi itu untuk melihat hasil. Tombol <b>BOOT</b> di ESP32 (tahan ±1 detik) = emergency stop.</section>

<section class="card"><h2>Status</h2><div id="status">—</div>
<div class="row" style="margin-top:10px">
<button class="secondary" onclick="refresh()">Refresh</button>
<button class="secondary" onclick="runCmd('stopscan',1,false)">Stop scan</button>
<button class="danger" onclick="if(confirm('Reboot ESP32?'))post('/api/reboot',{})">Reboot</button>
<label>Channel <input type="number" id="channel" min="1" max="13" value="1"></label>
<button class="secondary" onclick="post('/api/channel',{value:document.getElementById('channel').value})">Set channel</button>
</div><small>Channel dipakai tool seperti sniffpmkid. Mengubahnya di sini tidak memutus AP kontrol.</small></section>

<section class="card"><h2>Perintah custom (CLI Marauder)</h2>
<div class="row"><input type="text" id="custom" placeholder="mis. sniffpmkid -c 6  atau  join -a 0 -p password; pingscan">
<label>Timer <input type="number" id="customsec" min="1" max="3600" value="30"> detik</label>
<button onclick="runCustom()">Jalankan</button></div>
<small>Rantai perintah dengan titik koma (maks 4), mis. <span class="mono">join -a 0 -p password; pingscan</span>. Perintah instan (list/select/ssid/settings/channel/clearlist) tidak memutus AP.</small></section>

<div id="tools"></div>

<section class="card"><h2>Hasil / daftar</h2>
<div class="tabs" id="tabs"></div><div id="lists">—</div>
<div class="row" style="margin-top:10px">
<button class="secondary" onclick="runCmd('clearlist -a',1,false)">Clear AP</button>
<button class="secondary" onclick="runCmd('clearlist -c',1,false)">Clear station</button>
<button class="secondary" onclick="runCmd('clearlist -s',1,false)">Clear SSID</button>
</div>
<h2 style="margin-top:16px">SSID list (untuk beacon spam / evil portal)</h2>
<div class="row"><input type="text" id="ssidname" maxlength="32" placeholder="Nama SSID">
<button class="secondary" onclick="post('/api/ssid',{name:document.getElementById('ssidname').value})">Tambah SSID</button>
<button class="secondary" onclick="runCmd('ssid -a -g 20',1,false)">Generate 20 SSID</button></div>
</section>

<section class="card"><h2>Log kejadian</h2><pre id="log">—</pre>
<small>Output serial penuh tidak ditangkap di Web UI; yang ditampilkan adalah status, daftar hasil, dan log kejadian WebControl. Untuk capture PCAP/log file tetap perlu SD/serial (build ini tanpa SD).</small></section>
</main>
<script>
const TOOLS=[
["Wi-Fi scan / sniff","Scan AP + station","scanall",30,"Daftar AP dan client yang terhubung."],
["Wi-Fi scan / sniff","Sniff beacon","sniffbeacon",30,"Daftar access point di sekitar."],
["Wi-Fi scan / sniff","Sniff probe","sniffprobe",30,"Probe request dari client."],
["Wi-Fi scan / sniff","Sniff deauth","sniffdeauth",30,"Deteksi frame deauthentication."],
["Wi-Fi scan / sniff","Sniff PMKID/EAPOL","sniffpmkid",60,"Capture di channel terpilih."],
["Wi-Fi scan / sniff","Sniff Pwnagotchi","sniffpwn",30,"Deteksi Pwnagotchi."],
["Wi-Fi scan / sniff","Sniff raw","sniffraw",15,"Capture raw frame."],
["Wi-Fi scan / sniff","Sniff SAE","sniffsae",30,"Capture SAE commit."],
["Wi-Fi scan / sniff","Sniff multi-SSID","sniffmultissid",30,"Deteksi AP multi-SSID."],
["Wi-Fi scan / sniff","Sniff PineScan","sniffpinescan",30,"Deteksi Wi-Fi Pineapple."],
["Wi-Fi scan / sniff","Packet count","packetcount",15,"Hitung paket per channel."],
["Wi-Fi scan / sniff","MAC track","mactrack",30,"Lacak MAC yang terlihat."],
["Wi-Fi scan / sniff","Recon Wi-Fi","recon wifi",60,"Mode recon Wi-Fi."],
["Wi-Fi attack (target terpilih)","Deauth","attack -t deauth",15,"Butuh AP/station terpilih."],
["Wi-Fi attack (target terpilih)","Beacon spam (list)","attack -t beacon -l",20,"Butuh SSID list."],
["Wi-Fi attack (target terpilih)","Beacon spam (random)","attack -t beacon -r",20,"SSID acak."],
["Wi-Fi attack (target terpilih)","Probe spam","attack -t probe",15,"Probe request spam."],
["Wi-Fi attack (target terpilih)","Rickroll beacon","attack -t rickroll",20,"Beacon Rickroll."],
["Wi-Fi attack (target terpilih)","Bad message","attack -t badmsg",15,"Butuh target terpilih."],
["Wi-Fi attack (target terpilih)","Sleep","attack -t sleep",15,"Butuh target terpilih."],
["Wi-Fi attack (target terpilih)","Quiet","attack -t quiet",15,"Butuh target terpilih."],
["Wi-Fi attack (target terpilih)","CSA","attack -t csa",15,"Channel Switch Announcement."],
["Wi-Fi attack (target terpilih)","SAE","attack -t sae",15,"SAE attack."],
["Wi-Fi attack (target terpilih)","Evil Portal","evilportal -c start",60,"Butuh AP/SSID + HTML terkonfigurasi; tanpa SD HTML file tidak tersedia."],
["Bluetooth","Sniff BLE","sniffbt",30,"Scan perangkat BLE."],
["Bluetooth","Sniff AirTag","sniffbt -t airtag",30,"Deteksi AirTag/FindMy."],
["Bluetooth","Sniff Flipper","sniffbt -t flipper",30,"Deteksi Flipper Zero."],
["Bluetooth","Sniff Flock","sniffbt -t flock",30,"Deteksi Flock."],
["Bluetooth","Sniff Meta","sniffbt -t meta",30,"Deteksi perangkat Meta."],
["Bluetooth","Sniff skimmer","sniffskim",30,"Deteksi BLE skimmer."],
["Bluetooth","Recon BLE","recon ble",60,"Mode recon BLE."],
["Bluetooth","BLE spam (all)","blespam -t all",20,"Advertisement spam semua tipe."],
["Bluetooth","BLE spam SourApple","blespam -t sourapple",20,"Apple popup spam."],
["Bluetooth","BLE spam Google","blespam -t google",20,"Google Fast Pair spam."],
["Bluetooth","BLE spam Samsung","blespam -t samsung",20,"Samsung spam."],
["Bluetooth","BLE spam Windows","blespam -t windows",20,"Swift Pair spam."],
["Bluetooth","BLE spam Flipper","blespam -t flipper",20,"Flipper BLE spam."]
];
let state=null,tab="aps";
function esc(s){return String(s??"").replace(/[&<>"']/g,c=>({"&":"&amp;","<":"&lt;",">":"&gt;",'"':"&quot;","'":"&#39;"}[c]))}
async function post(path,data){
  const r=await fetch(path,{method:"POST",headers:{"Content-Type":"application/x-www-form-urlencoded"},body:new URLSearchParams(data)});
  const j=await r.json().catch(()=>({ok:false,message:"Respons tidak valid"}));
  alert(j.message||(j.ok?"OK":"Gagal")); refresh(); return j;
}
async function runCmd(cmd,sec,confirmRadio=true){
  sec=Math.max(1,Math.min(3600,parseInt(sec)||30));
  if(confirmRadio&&!confirm("Jalankan '"+cmd+"' selama "+sec+" detik?\nWi-Fi ajaib akan MATI selama tool jalan, lalu hidup lagi otomatis."))return;
  await post("/api/run",{cmd:cmd,seconds:sec});
}
function runCustom(){runCmd(document.getElementById("custom").value.trim(),document.getElementById("customsec").value)}
function renderTools(){
  const groups={};TOOLS.forEach((t,i)=>{(groups[t[0]]=groups[t[0]]||[]).push([t,i])});
  document.getElementById("tools").innerHTML=Object.entries(groups).map(([g,items])=>
   `<section class="card"><h2>${esc(g)}</h2><div class="grid">`+items.map(([t,i])=>
   `<div class="tool"><b>${esc(t[1])}</b><code>${esc(t[2])}</code><p>${esc(t[4])}</p>
    <div class="row"><label>Timer <input type="number" id="t${i}" min="1" max="3600" value="${t[3]}"> dtk</label>
    <button onclick="runCmd(TOOLS[${i}][2],document.getElementById('t${i}').value)">Run</button></div></div>`).join("")+"</div></section>").join("");
}
function table(headers,rows){
  if(!rows.length)return "<small>Kosong. Jalankan scan dulu, tunggu AP kembali, lalu refresh.</small>";
  return "<table><tr>"+headers.map(h=>`<th>${h}</th>`).join("")+"</tr>"+rows.join("")+"</table>";
}
function selBox(type,i,sel){return `<input type="checkbox" ${sel?"checked":""} onchange="post('/api/select',{type:'${type}',index:${i}})">`}
function renderLists(){
  const tabs=[["aps","AP"],["stations","Station"],["ble","BLE"],["ssids","SSID"],["airtags","AirTag"],["flippers","Flipper"],["probes","Probe SSID"]];
  document.getElementById("tabs").innerHTML=tabs.map(([k,n])=>`<button class="${tab===k?"on":""}" onclick="tab='${k}';renderLists()">${n} (${(state?.[k]||[]).length})</button>`).join("");
  const d=state||{};let html="";
  if(tab==="aps")html=table(["Pilih","#","SSID","BSSID","CH","RSSI","STA","Pkt"],(d.aps||[]).map(a=>`<tr><td>${selBox("ap",a.i,a.sel)}</td><td>${a.i}</td><td>${esc(a.ssid)||"<i>hidden</i>"}</td><td class="mono">${esc(a.bssid)}</td><td>${a.ch}</td><td>${a.rssi}</td><td>${a.sta}</td><td>${a.packets}</td></tr>`));
  if(tab==="stations")html=table(["Pilih","#","MAC","AP #","Pkt"],(d.stations||[]).map(s=>`<tr><td>${selBox("sta",s.i,s.sel)}</td><td>${s.i}</td><td class="mono">${esc(s.mac)}</td><td>${s.ap}</td><td>${s.packets}</td></tr>`));
  if(tab==="ble")html=table(["Pilih","#","Nama","MAC","Tipe","RSSI"],(d.ble||[]).map(b=>`<tr><td>${selBox("ble",b.i,b.sel)}</td><td>${b.i}</td><td>${esc(b.name)}</td><td class="mono">${esc(b.mac)}</td><td>${esc(b.type)}</td><td>${b.rssi}</td></tr>`));
  if(tab==="ssids")html=table(["Pilih","#","SSID","CH"],(d.ssids||[]).map(s=>`<tr><td>${selBox("ssid",s.i,s.sel)}</td><td>${s.i}</td><td>${esc(s.ssid)}</td><td>${s.ch}</td></tr>`));
  if(tab==="airtags")html=table(["#","MAC","RSSI"],(d.airtags||[]).map(a=>`<tr><td>${a.i}</td><td class="mono">${esc(a.mac)}</td><td>${a.rssi}</td></tr>`));
  if(tab==="flippers")html=table(["#","Nama","MAC","RSSI"],(d.flippers||[]).map(f=>`<tr><td>${f.i}</td><td>${esc(f.name)}</td><td class="mono">${esc(f.mac)}</td><td>${f.rssi}</td></tr>`));
  if(tab==="probes")html=table(["#","SSID","Request"],(d.probes||[]).map(p=>`<tr><td>${p.i}</td><td>${esc(p.ssid)}</td><td>${p.requests}</td></tr>`));
  document.getElementById("lists").innerHTML=html;
}
async function refresh(){
  try{
    const r=await fetch("/api/state",{cache:"no-store"});state=await r.json();
    document.getElementById("statusline").textContent=`${state.hardware} · Marauder ${state.version} · ${state.state} · heap bebas ${state.freeHeap} B`;
    document.getElementById("channel").value=state.channel;
    document.getElementById("status").innerHTML=
     `<span class="pill">State: ${esc(state.state)}</span> <span class="pill">Scan mode: ${state.scanMode}</span>
      <span class="pill">AP: ${state.counts.aps}</span> <span class="pill">Station: ${state.counts.stations}</span>
      <span class="pill">BLE: ${state.counts.ble}</span> <span class="pill">SSID: ${state.counts.ssids}</span>
      <p>Terakhir: <code>${esc(state.lastCommand||"-")}</code><br>${esc(state.lastResult||"")}</p>`;
    document.getElementById("log").textContent=(state.events||[]).join("\n")||"—";
    renderLists();
  }catch(e){document.getElementById("statusline").textContent="Tidak terhubung (AP mungkin sedang mati karena tool berjalan).";}
}
renderTools();refresh();setInterval(refresh,4000);
</script></body></html>)HTML";

} // namespace

WebControl web_control_obj;

void WebControl::addEvent(const String& message) {
  MutexGuard guard;
  const String line = "[" + String(millis() / 1000) + "s] " + message;
  events[event_head] = line;
  event_head = (event_head + 1) % EVENT_COUNT;
  if (event_size < EVENT_COUNT) event_size++;
  Serial.println("[WebControl] " + message);
}

void WebControl::normalizeIdleRadioFlags() {
  // WiFiScan::main() treats any SoftAP as "wifi_connected". The control AP is
  // not a joined network, so keep Marauder's radio state clean while idle.
  wifi_scan_obj.wifi_connected = false;
  wifi_scan_obj.wifi_initialized = false;
  if (state == STATE_IDLE && wifi_scan_obj.currentScanMode == SHOW_INFO) {
    wifi_scan_obj.currentScanMode = WIFI_SCAN_OFF;
  }
}

bool WebControl::startAP() {
  if (WiFi.softAPIP() == kControlIp && WiFi.softAPSSID() == kControlSsid) {
    ap_active = true;
    normalizeIdleRadioFlags();
    return true;
  }
  WiFi.persistent(false);
  WiFi.mode(WIFI_AP);
  WiFi.softAPConfig(kControlIp, kControlIp, IPAddress(255, 255, 255, 0));
  const bool ok = WiFi.softAP(kControlSsid, kControlPassword, 1, false, 4);
  delay(150);
  ap_active = ok && WiFi.softAPIP() == kControlIp;
  normalizeIdleRadioFlags();
  addEvent(ap_active ? "AP kontrol aktif di 192.168.4.1"
                     : "GAGAL mengaktifkan AP kontrol");
  return ap_active;
}

void WebControl::stopAPForTool() {
  // Close the HTTP listener first so it can be rebound cleanly after the
  // Marauder tool tears down/reinitialises the Wi-Fi driver and netif.
  server.end();
  WiFi.softAPdisconnect(true);
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
  delay(250);
  ap_active = false;
  wifi_scan_obj.wifi_connected = false;
  wifi_scan_obj.wifi_initialized = false;
  wifi_scan_obj.currentScanMode = WIFI_SCAN_OFF;
  addEvent("AP kontrol dimatikan untuk tool radio");
}

bool WebControl::queueCommand(const String& command, uint32_t seconds,
                              String& error, bool& radio_out) {
  String cmd = command;
  cmd.trim();
  if (cmd.length() == 0) { error = "Perintah kosong"; return false; }
  if (cmd.length() > kMaxCommandLength) {
    error = "Perintah terlalu panjang (maks 240 karakter)";
    return false;
  }
  if (seconds < 1 || seconds > 3600) {
    error = "Timer harus 1-3600 detik";
    return false;
  }
  String segments[4];
  if (splitSegments(cmd, segments, 4) == 0) {
    error = "Perintah kosong";
    return false;
  }
  const String tok = firstToken(cmd);
  if (cmd.indexOf("sethtmlstr") >= 0) {
    error = "sethtmlstr butuh serial; tidak bisa dari Web UI";
    return false;
  }
  if (tok == "update") {
    error = "Update firmware dari Web UI dinonaktifkan; flash lewat USB";
    return false;
  }

  MutexGuard guard;
  if (state != STATE_IDLE) {
    error = "Masih ada perintah/tool yang berjalan";
    return false;
  }
  radio_out = commandNeedsRadio(cmd);
  pending_command = cmd;
  pending_seconds = seconds;
  pending_radio = radio_out;
  pending_reboot = (tok == "reboot");
  // Give the HTTP response time to flush before the AP disappears.
  pending_execute_at = millis() + (radio_out ? 700 : 150);
  last_command = cmd;
  state = STATE_PENDING;
  addEvent("Antre: " + cmd + " (" + String(seconds) + " detik" +
           (radio_out ? ", radio" : ", instan") + ")");
  return true;
}

void WebControl::executeInstant(const String& command, uint32_t seconds) {
  String segments[4];
  const int n = splitSegments(command, segments, 4);
  {
    MutexGuard guard(pdMS_TO_TICKS(2000));
    for (int i = 0; i < n; i++) {
      const String tok = firstToken(segments[i]);
      if (tok == "stopscan") {
        recon_obj.stop();
        wifi_scan_obj.currentScanMode = WIFI_SCAN_OFF;
      } else if (tok == "channel") {
        const int idx = segments[i].indexOf("-s");
        if (idx >= 0) {
          int ch = segments[i].substring(idx + 2).toInt();
          if (ch < 1) ch = 1;
          if (ch > 13) ch = 13;
          wifi_scan_obj.set_channel = ch;
        }
      } else {
        cli_obj.runCommand(segments[i]);
      }
    }
  }
  if (wifi_scan_obj.currentScanMode == SHOW_INFO) {
    wifi_scan_obj.currentScanMode = WIFI_SCAN_OFF;
  }
  if (wifi_scan_obj.scanning() || recon_obj.active()) {
    // A supposedly instant command started a radio tool: enforce the timer
    // contract (AP off, auto-stop, AP restore) from this point.
    addEvent("Perintah instan memulai tool radio; timer diberlakukan");
    stopAPForTool();
    running_command = command;
    running_seconds = seconds;
    running_started_at = millis();
    running_deadline = running_started_at + seconds * 1000UL;
    not_scanning_since = 0;
    state = STATE_RUNNING;
    last_result = "Tool berjalan " + String(seconds) + " detik: " + command;
    return;
  }
  state = STATE_IDLE;
  last_result = "Perintah instan selesai: " + command;
  addEvent(last_result);
  normalizeIdleRadioFlags();
}

void WebControl::startRadioCommand(const String& command, uint32_t seconds) {
  stopAPForTool();
  String segments[4];
  const int n = splitSegments(command, segments, 4);
  for (int i = 0; i < n; i++) {
    addEvent("Menjalankan: " + segments[i]);
    cli_obj.runCommand(segments[i]);
    if (wifi_scan_obj.currentScanMode == SHOW_INFO) {
      wifi_scan_obj.currentScanMode = WIFI_SCAN_OFF;
    }
  }
  running_command = command;
  running_seconds = seconds;
  running_started_at = millis();
  running_deadline = running_started_at + seconds * 1000UL;
  not_scanning_since = 0;
  state = STATE_RUNNING;
  last_result = "Tool berjalan " + String(seconds) + " detik: " + command;
  addEvent(last_result);
}

void WebControl::stopTool(const char* reason) {
  addEvent(String("Menghentikan tool (") + reason + "): " + running_command);
  cli_obj.runCommand("stopscan");
  recon_obj.stop();
  wifi_scan_obj.shutdownBLE();
  WiFi.disconnect(true);
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_OFF);
  delay(300);
  wifi_scan_obj.wifi_connected = false;
  wifi_scan_obj.wifi_initialized = false;
  wifi_scan_obj.currentScanMode = WIFI_SCAN_OFF;
  state = STATE_IDLE;
  last_result = "Tool selesai (" + String(reason) + "): " + running_command;
  running_command = "";
  if (startAP()) {
    server.begin();
    addEvent("AP kontrol kembali aktif");
  }
}

void WebControl::executePending(uint32_t currentTime) {
  if (state != STATE_PENDING) return;
  if ((int32_t)(currentTime - pending_execute_at) < 0) return;
  const String command = pending_command;
  const uint32_t seconds = pending_seconds;
  const bool radio = pending_radio;
  const bool reboot = pending_reboot;
  pending_command = "";
  if (reboot) {
    addEvent("Reboot dari Web UI");
    delay(200);
    ESP.restart();
  }
  if (radio) {
    startRadioCommand(command, seconds);
  } else {
    executeInstant(command, seconds);
  }
}

String WebControl::stateJson() {
  MutexGuard guard(pdMS_TO_TICKS(2000));
  DynamicJsonDocument doc(24576);
  doc["version"] = MARAUDER_VERSION;
  doc["hardware"] = HARDWARE_NAME;
  doc["state"] = state == STATE_IDLE ? "idle"
                 : state == STATE_PENDING ? "pending" : "running";
  doc["scanMode"] = wifi_scan_obj.currentScanMode;
  doc["scanning"] = wifi_scan_obj.scanning();
  doc["recon"] = recon_obj.active();
  doc["apActive"] = ap_active;
  doc["channel"] = wifi_scan_obj.set_channel;
  doc["freeHeap"] = ESP.getFreeHeap();
  doc["uptimeSec"] = millis() / 1000;
  doc["lastCommand"] = last_command;
  doc["lastResult"] = last_result;
  doc["remainingSec"] = state == STATE_RUNNING
      ? (int32_t)(running_deadline - millis()) / 1000 : 0;

  JsonObject counts = doc.createNestedObject("counts");
  counts["aps"] = access_points ? access_points->size() : 0;
  counts["stations"] = stations ? stations->size() : 0;
  counts["ble"] = ble_devices ? ble_devices->size() : 0;
  counts["ssids"] = ssids ? ssids->size() : 0;

  JsonArray aps = doc.createNestedArray("aps");
  if (access_points) {
    const int cap = min(access_points->size(), 60);
    for (int i = 0; i < cap; i++) {
      const AccessPoint& ap = access_points->get(i);
      JsonObject o = aps.createNestedObject();
      o["i"] = i; o["ssid"] = ap.essid; o["bssid"] = webMacToString(ap.bssid);
      o["ch"] = ap.channel; o["rssi"] = ap.rssi; o["sel"] = ap.selected;
      o["sta"] = ap.stations ? ap.stations->size() : 0;
      o["packets"] = ap.packets; o["sec"] = ap.sec;
    }
  }
  JsonArray stas = doc.createNestedArray("stations");
  if (stations) {
    const int cap = min(stations->size(), 60);
    for (int i = 0; i < cap; i++) {
      const Station& st = stations->get(i);
      JsonObject o = stas.createNestedObject();
      o["i"] = i; o["mac"] = webMacToString(st.mac); o["ap"] = st.ap;
      o["sel"] = st.selected; o["packets"] = st.packets;
    }
  }
  JsonArray ble = doc.createNestedArray("ble");
  if (ble_devices) {
    const int cap = min(ble_devices->size(), 40);
    for (int i = 0; i < cap; i++) {
      const BleDevice& b = ble_devices->get(i);
      JsonObject o = ble.createNestedObject();
      o["i"] = i; o["mac"] = webMacToString(b.mac); o["name"] = b.name;
      o["type"] = b.device_type; o["rssi"] = b.rssi; o["sel"] = b.selected;
    }
  }
  JsonArray ssid_arr = doc.createNestedArray("ssids");
  if (ssids) {
    const int cap = min(ssids->size(), 40);
    for (int i = 0; i < cap; i++) {
      const ssid& s = ssids->get(i);
      JsonObject o = ssid_arr.createNestedObject();
      o["i"] = i; o["ssid"] = s.essid; o["ch"] = s.channel;
      o["sel"] = s.selected;
    }
  }
  JsonArray tags = doc.createNestedArray("airtags");
  if (airtags) {
    const int cap = min(airtags->size(), 20);
    for (int i = 0; i < cap; i++) {
      JsonObject o = tags.createNestedObject();
      o["i"] = i; o["mac"] = airtags->get(i).mac;
      o["rssi"] = airtags->get(i).rssi;
    }
  }
  JsonArray flips = doc.createNestedArray("flippers");
  if (flippers) {
    const int cap = min(flippers->size(), 20);
    for (int i = 0; i < cap; i++) {
      JsonObject o = flips.createNestedObject();
      o["i"] = i; o["mac"] = flippers->get(i).mac;
      o["name"] = flippers->get(i).name; o["rssi"] = flippers->get(i).rssi;
    }
  }
  JsonArray probes = doc.createNestedArray("probes");
  if (probe_req_ssids) {
    const int cap = min(probe_req_ssids->size(), 40);
    for (int i = 0; i < cap; i++) {
      JsonObject o = probes.createNestedObject();
      o["i"] = i; o["ssid"] = probe_req_ssids->get(i).essid;
      o["requests"] = probe_req_ssids->get(i).requests;
    }
  }
  JsonArray ev = doc.createNestedArray("events");
  for (uint8_t i = 0; i < event_size; i++) {
    const uint8_t idx = (event_head + EVENT_COUNT - event_size + i) % EVENT_COUNT;
    ev.add(events[idx]);
  }
  String out;
  serializeJson(doc, out);
  return out;
}

void WebControl::registerRoutes() {
  if (routes_registered) return;
  routes_registered = true;

  server.on("/", HTTP_GET, [this](AsyncWebServerRequest* request) {
    if (wifi_scan_obj.currentScanMode == WIFI_SCAN_EVIL_PORTAL) {
      request->send(200, "text/html", index_html ? index_html : "");
      return;
    }
    AsyncWebServerResponse* response =
        request->beginResponse(200, "text/html", kIndexHtml);
    response->addHeader("Cache-Control", "no-store");
    request->send(response);
  });

  server.on("/api/state", HTTP_GET, [this](AsyncWebServerRequest* request) {
    sendJson(request, 200, stateJson());
  });

  server.on("/api/run", HTTP_POST, [this](AsyncWebServerRequest* request) {
    String cmd;
    uint32_t seconds = 30;
    if (request->hasParam("cmd", true)) cmd = request->getParam("cmd", true)->value();
    if (request->hasParam("seconds", true)) {
      seconds = (uint32_t)request->getParam("seconds", true)->value().toInt();
    }
    String error;
    bool radio = false;
    if (!queueCommand(cmd, seconds, error, radio)) {
      sendJson(request, 400, jsonMessage(false, error));
      return;
    }
    sendJson(request, 200, jsonMessage(true, radio
        ? "Tool dimulai. Wi-Fi ajaib mati " + String(seconds) +
              " detik, lalu hidup lagi otomatis."
        : "Perintah instan dijalankan; AP tetap aktif."));
  });

  server.on("/api/select", HTTP_POST, [this](AsyncWebServerRequest* request) {
    if (state != STATE_IDLE) {
      sendJson(request, 409, jsonMessage(false, "Tool sedang berjalan"));
      return;
    }
    const String type = request->hasParam("type", true)
        ? request->getParam("type", true)->value() : "";
    const int index = request->hasParam("index", true)
        ? request->getParam("index", true)->value().toInt() : -1;
    MutexGuard guard;
    bool ok = false;
    if (type == "ap" && access_points && index >= 0 && index < access_points->size()) {
      AccessPoint ap = access_points->get(index);
      ap.selected = !ap.selected;
      access_points->set(index, ap);
      ok = true;
    } else if (type == "sta" && stations && index >= 0 && index < stations->size()) {
      Station st = stations->get(index);
      st.selected = !st.selected;
      stations->set(index, st);
      ok = true;
    } else if (type == "ble" && ble_devices && index >= 0 && index < ble_devices->size()) {
      BleDevice b = ble_devices->get(index);
      b.selected = !b.selected;
      ble_devices->set(index, b);
      ok = true;
    } else if (type == "ssid" && ssids && index >= 0 && index < ssids->size()) {
      ssid s = ssids->get(index);
      s.selected = !s.selected;
      ssids->set(index, s);
      ok = true;
    }
    if (ok) addEvent("Toggle pilih " + type + " #" + String(index));
    sendJson(request, ok ? 200 : 400,
             jsonMessage(ok, ok ? "Pilihan diubah" : "Index tidak valid"));
  });

  server.on("/api/ssid", HTTP_POST, [this](AsyncWebServerRequest* request) {
    if (state != STATE_IDLE) {
      sendJson(request, 409, jsonMessage(false, "Tool sedang berjalan"));
      return;
    }
    String name = request->hasParam("name", true)
        ? request->getParam("name", true)->value() : "";
    name.trim();
    if (name.length() == 0 || name.length() > 32) {
      sendJson(request, 400, jsonMessage(false, "Nama SSID harus 1-32 karakter"));
      return;
    }
    MutexGuard guard;
    const bool ok = wifi_scan_obj.addSSID(name);
    if (ok) addEvent("SSID ditambah: " + name);
    sendJson(request, ok ? 200 : 500,
             jsonMessage(ok, ok ? "SSID ditambah" : "Gagal menambah SSID"));
  });

  server.on("/api/channel", HTTP_POST, [this](AsyncWebServerRequest* request) {
    int ch = request->hasParam("value", true)
        ? request->getParam("value", true)->value().toInt() : 0;
    if (ch < 1 || ch > 13) {
      sendJson(request, 400, jsonMessage(false, "Channel harus 1-13"));
      return;
    }
    wifi_scan_obj.set_channel = ch;
    addEvent("Channel diatur ke " + String(ch));
    sendJson(request, 200, jsonMessage(true, "Channel = " + String(ch)));
  });

  server.on("/api/reboot", HTTP_POST, [this](AsyncWebServerRequest* request) {
    String error;
    bool radio = false;
    if (!queueCommand("reboot", 1, error, radio)) {
      sendJson(request, 409, jsonMessage(false, error));
      return;
    }
    sendJson(request, 200, jsonMessage(true, "Reboot… sambungkan ulang ke Wi-Fi ajaib"));
  });

  server.onNotFound([this](AsyncWebServerRequest* request) {
    if (wifi_scan_obj.currentScanMode == WIFI_SCAN_EVIL_PORTAL) {
      request->send(200, "text/html", index_html ? index_html : "");
      return;
    }
    request->redirect("/");
  });
}

void WebControl::setup() {
  if (!web_mutex) web_mutex = xSemaphoreCreateRecursiveMutex();
  pinMode(kBootPin, INPUT_PULLUP);
  pinMode(kLedPin, OUTPUT);
  digitalWrite(kLedPin, LOW);
  registerRoutes();
  if (startAP()) {
    server.begin();
  }
  addEvent("WebControl siap");
}

void WebControl::main(uint32_t currentTime) {
  executePending(currentTime);

  // BOOT button emergency stop while a tool is running.
  if (state == STATE_RUNNING) {
    digitalWrite(kLedPin, HIGH);
    if (digitalRead(kBootPin) == LOW) {
      if (boot_pressed_since == 0) boot_pressed_since = currentTime;
      if (!boot_stop_latched && currentTime - boot_pressed_since >= 800) {
        boot_stop_latched = true;
        stopTool("tombol BOOT");
      }
    } else {
      boot_pressed_since = 0;
      boot_stop_latched = false;
    }
  } else {
    digitalWrite(kLedPin, LOW);
    boot_pressed_since = 0;
    boot_stop_latched = false;
  }

  if (state == STATE_RUNNING) {
    if ((int32_t)(currentTime - running_deadline) >= 0) {
      stopTool("timer habis");
      return;
    }
    // Tool finished/failed on its own: restore the AP early instead of
    // leaving the user disconnected for the full timer.
    const bool active = wifi_scan_obj.scanning() || recon_obj.active();
    if (!active && currentTime - running_started_at > 3000) {
      if (not_scanning_since == 0) not_scanning_since = currentTime;
      if (currentTime - not_scanning_since > 2000) {
        stopTool("tool selesai sendiri");
        return;
      }
    } else {
      not_scanning_since = 0;
    }
    return;
  }

  if (state == STATE_IDLE) {
    normalizeIdleRadioFlags();
    // Self-heal if something (e.g. serial stopscan) tore the AP down.
    if (currentTime - last_ap_check > 2000) {
      last_ap_check = currentTime;
      const bool ap_ok = WiFi.softAPIP() == kControlIp &&
                         WiFi.softAPSSID() == kControlSsid;
      if (!ap_ok) {
        addEvent("AP kontrol tidak aktif; menghidupkan ulang");
        server.end();
        if (startAP()) server.begin();
      } else {
        ap_active = true;
      }
    }
  }
}

#endif // MARAUDER_WEB_CONTROL
