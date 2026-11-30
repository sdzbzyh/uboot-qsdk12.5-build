/* PA-220 K2 placeholder UI logic: read-only /api/* consumers + theme. */
(function(){
"use strict";
document.getElementById("t").onclick=function(){
  document.body.classList.toggle("light");
};
function text(id,v){var el=document.getElementById(id);if(el)el.textContent=v;}
function refresh(){
  fetch("/api/status").then(function(r){return r.ok?r.json():null;}).then(function(s){
    if(!s)return;text("state","U-Boot online");text("uptime",Math.floor(s.uptime_ms/1000));
  }).catch(function(){text("state","Unavailable");});
  fetch("/api/board").then(function(r){return r.ok?r.json():null;}).then(function(b){
    if(!b)return;text("board",b.board||"–");
    text("boardmeta",(b.cpu||"?")+" · "+Math.round((b.cpu_clock_hz||0)/1000000)+" MHz");
  }).catch(function(){});
  fetch("/api/network").then(function(r){return r.ok?r.json():null;}).then(function(n){
    if(!n)return;text("net",n.device_state||"?");
    text("netmeta","IP "+(n.ip||"–")+" · MAC "+(n.mac||"–"));
  }).catch(function(){});
}
refresh();
})();
