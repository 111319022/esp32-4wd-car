// phone_page.h — 手機遙控網頁（phone.cpp 在 http://192.168.4.1 送出）
// 改網頁直接改下面這段 HTML／CSS／JS；通訊格式見 phone.cpp 開頭的說明
#pragma once

#include <pgmspace.h>

const char PHONE_PAGE_HTML[] PROGMEM = R"PHONEPAGE(<!DOCTYPE html>
<html lang="zh-Hant"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1,maximum-scale=1,user-scalable=no,viewport-fit=cover">
<title>四驅車遙控</title>
<style>
:root{color-scheme:dark;--bg:#111;--pn:#1c1c1e;--ln:#3a3a3c;--tx:#eee;--dim:#8e8e93;--ok:#30d158;--warn:#ffd60a;--bad:#ff453a;--acc:#0a84ff}
*{box-sizing:border-box;-webkit-user-select:none;user-select:none;-webkit-tap-highlight-color:transparent}
html,body{margin:0;height:100%;background:var(--bg);color:var(--tx);font:14px/1.35 -apple-system,system-ui,"PingFang TC","Noto Sans TC",sans-serif;overflow:hidden;overscroll-behavior:none}
#app{height:100%;display:grid;gap:8px;padding:max(8px,env(safe-area-inset-top)) max(8px,env(safe-area-inset-right)) max(8px,env(safe-area-inset-bottom)) max(8px,env(safe-area-inset-left));
grid-template-columns:1fr;grid-template-rows:auto auto minmax(70px,1fr) auto minmax(200px,40vh);
grid-template-areas:"top" "dist" "log" "btn" "joy"}
@media (orientation:landscape){#app{grid-template-columns:minmax(200px,1fr) minmax(0,1.5fr);grid-template-rows:auto auto 1fr auto;grid-template-areas:"joy top" "joy dist" "joy log" "joy btn"}}
.top{grid-area:top;display:flex;gap:6px;flex-wrap:wrap;align-items:center}
.chip{background:var(--pn);border-radius:6px;padding:3px 8px;white-space:nowrap;font-variant-numeric:tabular-nums}
.ok{color:var(--ok)}.warn{color:var(--warn)}.bad{color:var(--bad)}
#st{font-weight:600}
.dist{grid-area:dist;display:grid;grid-template-columns:repeat(5,1fr);gap:6px}
.d{background:var(--pn);border-radius:6px;padding:3px 2px;text-align:center;font-variant-numeric:tabular-nums}
.d b{display:block;font-size:17px}.d span{color:var(--dim);font-size:11px}
.d.near{background:#5a1a15;color:#ffb3ad}.d.mid{background:#40370f}
#log{grid-area:log;background:#000;border:1px solid var(--ln);border-radius:6px;overflow-y:auto;font:11px/1.35 ui-monospace,Menlo,monospace;padding:4px 6px;white-space:pre-wrap;word-break:break-all;-webkit-user-select:text;user-select:text;touch-action:pan-y}
#log .S{color:var(--dim)}#log .i{color:#64d2ff}#log.nosnap .S{display:none}
.btn{grid-area:btn;display:flex;gap:6px;flex-wrap:wrap;align-items:center}
button{font:inherit;color:var(--tx);background:#2c2c2e;border:1px solid #48484a;border-radius:8px;padding:8px 11px}
button:disabled{opacity:.4}
button.on{background:var(--acc);border-color:var(--acc)}#ctl{background:#1e5e2c;border-color:#2b7a3b;font-weight:600}#ctl.stop{background:#7a1f19;border-color:#9b2a22}
#hn{touch-action:none;-webkit-user-select:none;user-select:none;-webkit-touch-callout:none}
label{color:var(--dim);font-size:12px;display:flex;align-items:center;gap:3px}
#joy{grid-area:joy;position:relative;background:var(--pn);border:1px solid var(--ln);border-radius:14px;touch-action:none;overflow:hidden}
#joy .lab{position:absolute;left:0;right:0;top:8px;text-align:center;color:var(--dim);font-size:12px;pointer-events:none}
#base{position:absolute;border-radius:50%;border:2px solid #48484a;background:rgba(255,255,255,.03);pointer-events:none}
#base:before,#base:after{content:"";position:absolute;background:#3a3a3c}
#base:before{left:50%;top:8%;bottom:8%;width:2px;margin-left:-1px}#base:after{top:50%;left:8%;right:8%;height:2px;margin-top:-1px}
.kn{position:absolute;width:64px;height:64px;margin:-32px 0 0 -32px;border-radius:50%;background:#636366;pointer-events:none;box-shadow:0 2px 8px rgba(0,0,0,.5)}
#joy.act .kn{background:var(--acc)}#joy.act #base{border-color:var(--acc)}#joy.off{opacity:.35}
body.alert #app{box-shadow:inset 0 0 0 5px var(--bad)}
</style></head><body><div id="app">
<div class="top"><span id="conn" class="chip">連線中…</span><span id="st" class="chip">—</span><span id="mode" class="chip">—</span><span id="src" class="chip">—</span><span id="bat" class="chip">—</span></div>
<div class="dist"><div class="d" id="dl"><span>左前</span><b>—</b></div><div class="d" id="dc"><span>正前</span><b>—</b></div><div class="d" id="dr"><span>右前</span><b>—</b></div><div class="d" id="ol"><span>左輪</span><b>—</b></div><div class="d" id="or"><span>右輪</span><b>—</b></div></div>
<div id="log" class="nosnap"></div>
<div class="btn"><button id="ctl">開始遙控</button><button id="md" disabled>切換模式</button><button id="ut" disabled>掉頭</button><button id="bo" disabled>加速</button><button id="hn" disabled>喇叭</button><button id="hl" disabled>大燈</button>
<label><input type="checkbox" id="snap">快照</label><label><input type="checkbox" id="vib" checked>震動</label>
<button id="pause">暫停捲動</button><button id="save">存檔</button><button id="clr">清除</button></div>
<div class="off" id="joy"><div class="lab">在這裡任何位置按住拖動：上下 = 前進後退、左右 = 轉彎</div><div id="base"></div><div class="kn" id="kn"></div></div>
</div><script>
"use strict";
const $=id=>document.getElementById(id);
let ws=null,cfg={stop:25,side:10,iv:50},ctl=false,boost=false,horn=false,T=0,S=0,timer=null,paused=false,lastMsg=0,vt=null,padName=0;
const MAXL=1500,DEAD=0.08,lines=[];
const PH={off:"WiFi 關閉",wifi:"—",view:"只看 LOG",wait:"放開搖桿後才能開",lost:"失聯，已停車",ok:"遙控中"};
const AUTO={CRUISE:"直行",BACKUP:"後退",TURN:"轉向",ESCAPE:"脫困"};
function setConn(t,c){const e=$("conn");e.textContent=t;e.className="chip "+c}
function connect(){
 setConn("連線中…","warn");
 const w=new WebSocket("ws://"+location.hostname+":81/");ws=w;
 w.onopen=()=>{setConn("已連線","ok");lastMsg=Date.now()};
 w.onclose=()=>{if(ws!==w)return;ws=null;setConn("斷線，重連中…","bad");stopCtl(false);setTimeout(connect,1000)};
 w.onerror=()=>{try{w.close()}catch(e){}};
 w.onmessage=e=>onMsg(e.data);
}
function send(s,force){if(ws&&ws.readyState===1&&(force||ws.bufferedAmount===0)){ws.send(s);return true}return false}
function onMsg(d){
 lastMsg=Date.now();const t=d[0],b=d.slice(2);
 if(t==="s"){try{status(JSON.parse(b))}catch(e){}}
 else if(t==="l")addLine(b);
 else if(t==="i")addLine(b,"i");
 else if(t==="v")vib(+b||200);
 else if(t==="k"){try{Object.assign(cfg,JSON.parse(b))}catch(e){}}
}
function setD(id,txt,cls){const e=$(id);e.querySelector("b").textContent=txt;e.className="d "+(cls||"")}
function distCls(v,lim){return v<lim?"near":v<lim*2?"mid":""}
function status(s){
 padName=s.pad?s.src:0;
 if(s.pad&&ctl){stopCtl(true);addLine("手把使用中，手機改成只看 LOG","i")}
 let st=s.pad?"手把使用中（"+s.src+"）":(PH[s.ph]||s.ph);
 if(s.as)st+="・前方太近，禁止前進";
 if(s.ut&&s.ut!=="-")st+="・掉頭中";
 $("ut").classList.toggle("on",!!s.ut&&s.ut!=="-");
 $("hl").classList.toggle("on",!!s.hl);
 const e=$("st");e.textContent=st;e.className="chip "+(s.ph==="ok"&&!s.as?"ok":s.ph==="lost"||s.as?"bad":s.ph==="wait"?"warn":"");
 $("mode").textContent=s.mode==="AUTO"?"自動避障・"+(AUTO[s.auto]||s.auto):"手動";
 $("mode").className="chip "+(s.mode==="AUTO"?"warn":"");
 $("src").textContent="輸入："+(s.src==="PH"?"手機":s.src==="-"?"無":s.src);
 const b=$("bat");b.textContent=s.bat<5?"電池：沒接（"+s.bat.toFixed(2)+" V）":"電池 "+s.bat.toFixed(2)+" V";
 b.className="chip "+(s.crit?"bad":s.low?"warn":"ok");
 setD("dl",s.dl>=300?"—":s.dl,distCls(s.dl,cfg.side));
 setD("dc",s.dc>=300?"—":s.dc,distCls(s.dc,cfg.stop));
 setD("dr",s.dr>=300?"—":s.dr,distCls(s.dr,cfg.side));
 setD("ol",s.ol+"%");setD("or",s.or+"%");
 if(s.cl!==s.ol||s.cr!==s.or){$("ol").title=$("or").title="指令 "+s.cl+"/"+s.cr}
}
function addLine(text,cls){
 if(!cls){const m=/^#\d+ \S+ ([ES]) /.exec(text);cls=m?m[1]:"E"}
 lines.push(text);if(lines.length>MAXL*2)lines.splice(0,MAXL);
 const L=$("log"),d=document.createElement("div");d.className=cls;d.textContent=text;L.appendChild(d);
 while(L.childNodes.length>MAXL)L.removeChild(L.firstChild);
 if(!paused)L.scrollTop=L.scrollHeight;
}
function vib(ms){
 if($("vib").checked&&navigator.vibrate)navigator.vibrate(ms);
 document.body.classList.add("alert");clearTimeout(vt);vt=setTimeout(()=>document.body.classList.remove("alert"),ms+200);
}
function tick(){send("c "+T+" "+S+" "+(boost?1:0)+" "+(horn?1:0))}
function setPads(on){$("joy").classList.toggle("off",!on);$("md").disabled=!on;$("ut").disabled=!on;$("bo").disabled=!on;$("hn").disabled=!on;$("hl").disabled=!on;if(!on)setHorn(false)}
function startCtl(){
 if(!ws||ws.readyState!==1){addLine("還沒連上車子","i");return}
 if(padName){addLine("手把使用中，手機只能看 LOG","i");return}
 ctl=true;T=S=0;boost=false;$("bo").classList.remove("on");
 $("ctl").textContent="停止遙控";$("ctl").classList.add("stop");setPads(true);
 timer=setInterval(tick,cfg.iv||50);tick();
}
function stopCtl(notify){
 if(!ctl)return;ctl=false;clearInterval(timer);timer=null;T=S=0;boost=false;
 if(notify)send("x",true);
 $("ctl").textContent="開始遙控";$("ctl").classList.remove("stop");$("bo").classList.remove("on");setPads(false);
 joy.reset(false);
}
// 浮動搖桿：在搖桿區任何位置按下，那裡就是中心；拖動距離 / 半徑 = 推多少（超過半徑算推到底）
function joystick(el){
 let id=null,ox=0,oy=0;const base=$("base"),kn=$("kn");
 const radius=()=>{const r=el.getBoundingClientRect();return Math.max(50,Math.min(90,Math.min(r.width,r.height)*.28))};
 function place(cx,cy){const r=el.getBoundingClientRect(),R=radius();
  base.style.width=base.style.height=2*R+"px";base.style.left=(cx-r.left-R)+"px";base.style.top=(cy-r.top-R)+"px";
  kn.style.left=(cx-r.left)+"px";kn.style.top=(cy-r.top)+"px"}
 function center(){const r=el.getBoundingClientRect();place(r.left+r.width/2,r.top+r.height/2)}
 const shape=v=>{const a=Math.abs(v);return a<DEAD?0:Math.round(Math.sign(v)*(a-DEAD)/(1-DEAD)*512)};
 function upd(e){
  const R=radius();let dx=(e.clientX-ox)/R,dy=(oy-e.clientY)/R;const m=Math.hypot(dx,dy);
  if(m>1){dx/=m;dy/=m}
  T=shape(dy);S=shape(dx);
  const r=el.getBoundingClientRect();kn.style.left=(ox+dx*R-r.left)+"px";kn.style.top=(oy-dy*R-r.top)+"px";
 }
 function reset(sendNow){id=null;el.classList.remove("act");T=S=0;center();if(sendNow&&ctl)tick()}
 el.addEventListener("pointerdown",e=>{if(!ctl||id!==null)return;id=e.pointerId;try{el.setPointerCapture(id)}catch(x){}
  ox=e.clientX;oy=e.clientY;place(ox,oy);el.classList.add("act");upd(e);tick();e.preventDefault()});
 el.addEventListener("pointermove",e=>{if(e.pointerId===id){upd(e);e.preventDefault()}});
 const end=e=>{if(e.pointerId===id)reset(true)};
 for(const ev of ["pointerup","pointercancel","lostpointercapture"])el.addEventListener(ev,end);
 window.addEventListener("resize",()=>{if(id===null)center()});
 center();
 return {reset};
}
const joy=joystick($("joy"));
$("ctl").onclick=()=>ctl?stopCtl(true):startCtl();
$("md").onclick=()=>{if(ctl)send("m",true)};
$("ut").onclick=()=>{if(ctl)send("u",true)};
$("hl").onclick=()=>{if(ctl)send("l",true)};
$("bo").onclick=()=>{boost=!boost;$("bo").classList.toggle("on",boost)};
// 喇叭：按住才響、放開就停（D31）
function setHorn(on){if(horn===on)return;horn=on;$("hn").classList.toggle("on",on);if(ctl)tick()}
{const h=$("hn");h.addEventListener("pointerdown",e=>{if(!ctl)return;try{h.setPointerCapture(e.pointerId)}catch(x){}setHorn(true);e.preventDefault()});
 for(const ev of ["pointerup","pointercancel","lostpointercapture"])h.addEventListener(ev,()=>setHorn(false));
 h.addEventListener("contextmenu",e=>e.preventDefault())}
$("snap").onchange=()=>$("log").classList.toggle("nosnap",!$("snap").checked);
$("pause").onclick=()=>{paused=!paused;$("pause").classList.toggle("on",paused);if(!paused)$("log").scrollTop=1e9};
$("clr").onclick=()=>{$("log").textContent=""};
$("save").onclick=()=>{
 const t=new Date(),p=n=>String(n).padStart(2,"0");
 const a=document.createElement("a");a.href=URL.createObjectURL(new Blob([lines.join("\n")+"\n"],{type:"text/plain"}));
 a.download="car_log_"+t.getFullYear()+p(t.getMonth()+1)+p(t.getDate())+"_"+p(t.getHours())+p(t.getMinutes())+".txt";
 document.body.appendChild(a);a.click();a.remove();
};
document.addEventListener("visibilitychange",()=>{if(document.hidden)stopCtl(true)});
window.addEventListener("pagehide",()=>stopCtl(true));
setInterval(()=>{
 if(!ws||ws.readyState!==1)return;
 if(!ctl)send("p",true);
 if(Date.now()-lastMsg>3000){setConn("沒有回應，重連中…","bad");try{ws.close()}catch(e){}}
},1000);
connect();
</script></body></html>)PHONEPAGE";
