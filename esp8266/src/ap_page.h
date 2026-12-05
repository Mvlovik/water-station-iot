#pragma once

#include <Arduino.h>

static const char AP_PAGE[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="ru">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Water Station</title>
<style>
*{box-sizing:border-box}body{margin:0;background:#14181d;color:#d8dee6;font:14px system-ui,Arial,sans-serif}
.wrap{max-width:900px;margin:0 auto;padding:16px}
h1{font-size:20px;margin:0 0 12px;color:#7fd1ff}
h2{font-size:14px;margin:0 0 10px;color:#9fb0c0}
.card{background:#1c232b;border:1px solid #2b3540;border-radius:10px;padding:14px;margin-bottom:14px}
.grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(140px,1fr));gap:10px}
.val{background:#11161b;border-radius:8px;padding:10px}.val .k{font-size:11px;color:#8293a5;text-transform:uppercase}
.val .v{font-size:20px;font-weight:700;margin-top:3px}
.row{display:flex;gap:8px;flex-wrap:wrap;align-items:end}.row label{display:flex;flex-direction:column;gap:4px;font-size:12px;color:#93a4b5}
input,select{background:#11161b;border:1px solid #33404d;color:#d8dee6;border-radius:6px;padding:7px 8px;font-size:13px}
button{background:#2d6cdf;border:0;color:#fff;border-radius:6px;padding:8px 12px;font-size:13px;cursor:pointer}
button.alt{background:#374553}button.warn{background:#a33b3b}button.ok{background:#2f7d4a}
.badge{display:inline-block;padding:2px 7px;border-radius:10px;font-size:11px;background:#2a3541}
.badge.on{background:#245c3a;color:#9ff0bd}.badge.off{background:#5a2b2b;color:#ffb3b3}
.muted{color:#8293a5;font-size:12px}.fault{color:#ff8a8a;font-weight:600}
#log{white-space:pre-wrap;font:12px monospace;color:#9fb0c0;min-height:18px}
#journal{white-space:pre-wrap;font:12px monospace;color:#9fb0c0;margin:0;max-height:220px;overflow-y:auto}
</style>
</head>
<body><div class="wrap">
<h1>Water Station · AP</h1>
<div class="card">
  <div class="row" style="justify-content:space-between">
    <div>WiFi: <span id="wifi" class="badge">—</span> · TCP: <span id="tcp" class="badge">—</span> · STM32: <span id="stm32" class="badge">—</span></div>
    <div class="muted">AP: <b>Water Station</b> / <b>WaterStation</b></div>
  </div>
  <div class="muted" id="netline">—</div>
</div>

<div class="card">
  <h2>Телеметрия</h2>
  <div class="grid">
    <div class="val"><div class="k">Давление, бар</div><div class="v" id="p">—</div></div>
    <div class="val"><div class="k">Ток насоса, А</div><div class="v" id="c1">—</div></div>
    <div class="val"><div class="k">Ток полива, А</div><div class="v" id="c2">—</div></div>
    <div class="val"><div class="k">Температура, °C</div><div class="v" id="temp">—</div></div>
    <div class="val"><div class="k">Режим насоса</div><div class="v" id="pm">—</div></div>
    <div class="val"><div class="k">Приоритет</div><div class="v" id="pr">—</div></div>
  </div>
  <div class="muted" style="margin-top:10px">Аварии насоса: <span id="pf" class="fault">—</span><br>
  Аварии полива: <span id="wf" class="fault">—</span></div>
</div>

<div class="card">
  <h2>Журнал</h2>
  <pre id="journal">—</pre>
</div>

<div class="card">
  <h2>Управление</h2>
  <div class="row">
    <button class="ok" onclick="cmd('pump_fill')">Накачать до верхнего</button>
    <button class="alt" onclick="cmd('pump_wait_low')">Ждать нижний порог</button>
    <button class="warn" onclick="cmd('pump_disable')">Выключить насовсем</button>
    <button class="alt" onclick="cmd('pump_auto')">Авто</button>
  </div>
  <div class="row" style="margin-top:8px">
    <button class="ok" onclick="cmd('water_on')">Полив вкл</button>
    <button class="warn" onclick="cmd('water_off')">Полив выкл</button>
    <button class="alt" onclick="cmd('priority_pump')">Приоритет: насос</button>
    <button class="alt" onclick="cmd('priority_water')">Приоритет: полив</button>
    <button class="warn" onclick="cmd('clear_faults')">Сбросить все ошибки</button>
  </div>
  <div id="log" style="margin-top:8px"></div>
</div>

<div class="card">
  <h2>Настройки STM32</h2>
  <div class="row">
    <label>Давление вкл, бар<input id="pon" type="number" step="0.01" min="0.1" max="4.8"></label>
    <label>Давление выкл, бар<input id="poff" type="number" step="0.01" min="0.2" max="4.9"></label>
    <label>Макс. время, с<input id="tmax" type="number" min="1" max="86400"></label>
  </div>
  <div class="row" style="margin-top:8px">
    <label>Ток насоса min, А<input id="ipmin" type="number" step="0.01" min="0" max="30"></label>
    <label>Ток насоса max, А<input id="ipmax" type="number" step="0.01" min="0" max="30"></label>
    <label>Ток полива min, А<input id="iwmin" type="number" step="0.01" min="0" max="30"></label>
    <label>Ток полива max, А<input id="iwmax" type="number" step="0.01" min="0" max="30"></label>
    <button class="ok" onclick="saveSettings()">Сохранить настройки</button>
  </div>
  <div class="muted" id="cfgstate" style="margin-top:6px">—</div>
</div>

<div class="card">
  <h2>WiFi и роутер</h2>
  <div class="row">
    <label>SSID<input id="ssid" maxlength="32" placeholder="WiFi"></label>
    <label>Пароль<input id="pass" type="password" maxlength="64" placeholder="пароль"></label>
    <label>Host<input id="host" maxlength="63" placeholder="192.168.10.1"></label>
    <label>Port<input id="port" type="number" min="1" max="65535"></label>
    <button class="alt" onclick="scan()">Сканировать</button>
    <button class="ok" onclick="saveWifi()">Сохранить и перезагрузить</button>
  </div>
  <div class="muted" id="scanlist" style="margin-top:6px"></div>
</div>

<script>
const $ = id => document.getElementById(id);
const MODES = ['AUTO','FILL','WAIT_LOW','DISABLED'];
function badge(el,on,textOn,textOff){el.className='badge '+(on?'on':'off');el.textContent=on?textOn:textOff;}
function faultText(v){if(!v)return 'нет';const a=[];if(v&1)a.push('таймаут');if(v&2)a.push('давление');if(v&4)a.push('ток');if(v&8)a.push('залипание');return a.join(', ')||('0x'+v.toString(16));}
function num(id,v){if(v===undefined||v===null)return; const el=$(id); if(document.activeElement!==el) el.value=v;}
async function refresh(){
  try{
    const r=await fetch('/api/state'); const d=await r.json();
    badge($('wifi'),d.net.wifi,'OK','нет'); badge($('tcp'),d.net.tcp,'OK','нет'); badge($('stm32'),d.net.stm32,'OK','нет');
    $('netline').textContent = 'state='+d.net.state+' · IP '+d.net.ip+' · RSSI '+d.net.rssi+' · '+d.net.host+':'+d.net.port;
    const pv=((d.flags??0)&0x10)!==0;
    $('p').textContent=pv?(d.p??0).toFixed(2):'—';
    $('c1').textContent=(d.c1??0).toFixed(3); $('c2').textContent=(d.c2??0).toFixed(3);
    $('temp').textContent=(d.temp??0).toFixed(1); $('pm').textContent=MODES[d.pm]||('#'+d.pm);
    $('pr').textContent=d.pr?'полив':'насос';
    $('pf').textContent=faultText(d.pf); $('wf').textContent=faultText(d.wf);
    if(d.cfg&&d.cfg.valid){ $('cfgstate').textContent='Настройки получены от STM32'; num('pon',d.cfg.pon);num('poff',d.cfg.poff);num('tmax',d.cfg.tmax);num('ipmin',d.cfg.ipmin);num('ipmax',d.cfg.ipmax);num('iwmin',d.cfg.iwmin);num('iwmax',d.cfg.iwmax); }
    else $('cfgstate').textContent='Настройки ещё не получены';
  }catch(e){$('netline').textContent='нет связи с AP-страницей';}
}
async function cmd(c){
  $('log').textContent='→ '+c;
  const r=await fetch('/api/cmd',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:new URLSearchParams({cmd:c})});
  $('log').textContent=(await r.text());
}
async function saveSettings(){
  const b=new URLSearchParams({pon:$('pon').value,poff:$('poff').value,tmax:$('tmax').value,ipmin:$('ipmin').value,ipmax:$('ipmax').value,iwmin:$('iwmin').value,iwmax:$('iwmax').value});
  $('log').textContent='→ сохранение настроек STM32';
  const r=await fetch('/api/settings',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:b});
  $('log').textContent=await r.text();
}
async function saveWifi(){
  const b=new URLSearchParams({ssid:$('ssid').value,pass:$('pass').value,host:$('host').value,port:$('port').value});
  $('log').textContent='→ сохранение WiFi, перезагрузка...';
  await fetch('/api/wifi',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:b});
}
async function scan(){
  const r=await fetch('/api/scan'); const a=await r.json();
  $('scanlist').innerHTML='';
  for(const n of a.networks||[]){
    const b=document.createElement('button'); b.className='alt'; b.textContent=n.ssid+' ('+n.rssi+')';
    b.onclick=()=>{ $('ssid').value=n.ssid; }; $('scanlist').appendChild(b); $('scanlist').appendChild(document.createTextNode(' '));
  }
}
function fmtUptime(s){s=Math.max(0,s|0);const h=Math.floor(s/3600),m=Math.floor((s%3600)/60),x=s%60;return (h?h+':':'')+String(m).padStart(2,'0')+':'+String(x).padStart(2,'0');}
const CAT={error:'ошибка',warning:'внимание',recovery:'восстановление',info:'инфо'};
async function loadJournal(){
  try{
    const r=await fetch('/api/logs'); const d=await r.json();
    const a=(d.logs||[]).slice().reverse();
    $('journal').textContent = a.length
      ? a.map(x=>'['+fmtUptime(x.t)+'] '+(CAT[x.c]||x.c)+': '+x.m).join('\n')
      : '—';
  }catch(e){}
}
(async()=>{ await fetch('/api/state').then(r=>r.json()).then(d=>{ if(d.cfg&&d.cfg.valid){num('pon',d.cfg.pon);num('poff',d.cfg.poff);num('tmax',d.cfg.tmax);num('ipmin',d.cfg.ipmin);num('ipmax',d.cfg.ipmax);num('iwmin',d.cfg.iwmin);num('iwmax',d.cfg.iwmax);} }); setInterval(refresh,1000); setInterval(loadJournal,5000); refresh(); loadJournal(); })();
</script>
</div></body></html>
)rawliteral";
