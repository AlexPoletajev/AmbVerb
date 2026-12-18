"use strict";
if (location.protocol === "file:") {
  for (const a of document.querySelectorAll("a[data-offline]")) a.href = a.dataset.offline;
}
const $=id=>document.getElementById(id);
const solo=Array.from(document.querySelectorAll("audio"));
const main=$("main-audio");
const data=window.ambverbLevels;
solo.forEach(el=>el.addEventListener("play",()=>solo.forEach(other=>{if(other!==el)other.pause()})));
function markers(track,box,cues){
 const buttons=cues.map(([time,name])=>{
    const button=document.createElement("button");
    button.textContent=name;
    button.addEventListener("click",()=>{
      track.currentTime=time;
      track.play().catch(()=>{track.controls=true});
    });
    $(box).append(button);
    return button;
 });
 function mark(){
   const current=track.currentTime;
   buttons.forEach((b,i)=>b.setAttribute("aria-pressed",current>=cues[i][0]&&(i===buttons.length-1||current<cues[i+1][0])));
 }
 ["timeupdate","seeked","loadedmetadata","play"].forEach(event=>track.addEventListener(event,mark));
 mark();
}
markers(main,"marks",[[0,"Dry reference"],[4.5,"Bright hall"]]);
markers($("distance-audio"),"distances",[[0,"10%"],[3,"40%"],[6,"70%"]]);
markers($("stereo-audio"),"stereo",[[0,"Direct sound"],[4.5,"Stereo insert"]]);
function pathRows(){
 const layers=$("layers"), rows=$("rows"), span=7;
 const labels=["Direct","Early reflections","Late reverb","Full mix"];
 const colours=["#8ccfff","#ffb579","#66ecd4","#dfcfff"];
 const balance=$("balance");
 let active=-1;
 const buttons=labels.map((label,i)=>{
   const button=document.createElement("button"), name=document.createElement("b");
   const signal=document.createElement("span"), marker=document.createElement("i");
   const svg=document.createElementNS("http://www.w3.org/2000/svg","svg");
   const trace=document.createElementNS(svg.namespaceURI,"path");
   svg.setAttribute("viewBox","0 0 840 100");svg.setAttribute("preserveAspectRatio","none");
   svg.setAttribute("aria-hidden","true");trace.setAttribute("stroke","currentColor");trace.setAttribute("stroke-width","2");
   function draw(){
     const gain=balance.checked?data.soloTrimDb[i]:0;
     const trim=document.createElement("em");
     trim.textContent=(gain>0?"+":"")+gain.toFixed(1)+" dB";
     name.textContent=label;name.append(trim);
     trace.setAttribute("d",data.pathPeaks[i].map((p,t)=>{
       const db=p>0?20*Math.log10(p/1000)+gain:-60;
       const h=Math.max(1,Math.min(50,(db+60)*50/60));
       return "M"+(3*t+1)+" "+(50-h)+"v"+(2*h);
     }).join(" "));
   }
   draw();
   svg.append(trace);signal.append(svg,marker);signal.className="signal";
   button.style.setProperty("--wave",colours[i]);button.type="button";button.append(name,signal);
   button.setAttribute("aria-pressed","false");
   button.setAttribute("aria-label","Play "+label.toLowerCase()+" from "+(i*span)+" seconds");
   button.addEventListener("click",()=>{layers.currentTime=i*span;layers.play().catch(()=>{layers.controls=true})});
   rows.append(button);
   return {button,marker,draw};
 });
 balance.addEventListener("change",()=>{
   const at=layers.ended?0:layers.currentTime, resume=!layers.paused;
   layers.pause();
   layers.src=balance.checked?"paths-matched.mp3":"paths.mp3";
   layers.currentTime=at;
   buttons.forEach(b=>b.draw());
   if(resume)layers.play().catch(()=>{layers.controls=true});
 });
 function sync(){
    const t=layers.currentTime;
    const i=layers.ended ? -1 : Math.min(3,Math.floor(t/span));
    if(active!==i){
      active=i;
      buttons.forEach((v,j)=>v.button.setAttribute("aria-pressed",i===j));
      $("now").textContent=i<0?"Choose any row to listen again.":labels[i]+" · "+(i*span)+"–"+((i+1)*span)+" s";
    }
    if(i>=0)buttons[i].marker.style.left=Math.min(100,100*(t/span-i))+"%";
 }
 function advance(){sync();if(!layers.paused&&!layers.ended)requestAnimationFrame(advance)}
 layers.addEventListener("play",advance);
 ["seeking","seeked","pause","timeupdate","ended"].forEach(event=>layers.addEventListener(event,sync));
}
pathRows();
const ctx=$("heat").getContext("2d");
const ramp=[[17,25,32],[32,86,89],[43,165,155],[103,238,211],[247,246,209]];
function colour(value){
 const t=Math.max(0,Math.min(3.999,(value+88)/17)), i=Math.floor(t);
 return "rgb("+ramp[i].map((v,n)=>Math.round(v+(t-i)*(ramp[i+1][n]-v))).join(",")+")";
}
function paint(){
 for(let n=0;n<8;n++){
  for(let bin=0;bin<230;bin++){
   const ref=bin<90;
   const val=ref?data.reference[n][bin]:data.output[n][bin-90];
   ctx.fillStyle=colour(val);
   ctx.fillRect(bin*8,n*52,7,48);
  }
 }
 ctx.fillStyle="#ffba7d";
 ctx.fillRect(719,0,3,416);
}
function tick(){
 const t=main.currentTime;
 $("cursor").style.left=Math.min(100,t/11.5*100)+"%";
 $("active-part").textContent=t<4.5?"Dry reference":"Bright hall";
 $("time").textContent=t.toFixed(2)+" s";
}
function frame(){tick();if(!main.paused&&!main.ended)requestAnimationFrame(frame)}
main.addEventListener("play",frame);
["seeked","pause","timeupdate"].forEach(event=>main.addEventListener(event,tick));
function layout(){
 const n=Number($("order").value);
 const channels=(n+1)**2;
 $("summary").textContent=channels+" in · "+channels+" out · "+(channels<=16?16:channels<=32?32:64)+" delay lines";
 $("channel-map").replaceChildren();
 for(let i=0;i<channels;i++){
  const bit=document.createElement("span");
  if(i>0&&Number.isInteger(Math.sqrt(i)))bit.className="break";
  bit.title="ACN "+i;
  bit.style.height=(38+Math.floor(Math.sqrt(i))*8)+"%";
  $("channel-map").append(bit);
 }
}
$("order").addEventListener("change",layout);
layout();paint();tick();

const views=Array.from($("views").querySelectorAll("button"));
views.forEach((v,i)=>v.addEventListener("click",()=>{
 views.forEach((q,j)=>q.setAttribute("aria-pressed",i===j));
 $("plugin-screen").src=i?"Impulse.png":"AmbVerb.png";
 $("plugin-screen").alt=i?"The seventh-order Bright hall impulse, with direct, early and late paths":"AmbVerb editor on a 64-channel bus with Studio selected";
 $("screen-note").textContent=i?
  "Bright hall at 48 kHz. A separate W + Y probe measures the response. The plot shows the peak across ACN outputs. The screenshot uses the default mix. The listening comparison above uses separate early and late levels.":
  "Studio at 48 kHz. The green circle and the purple diamond set the two decay targets. Drag the room wall in the plug-in to change the delay.";
}));
