
(()=>{'use strict';
const $=id=>document.getElementById(id);
const canvas=$('stick'), ctx=canvas.getContext('2d');
const graph=$('history'), gctx=graph.getContext('2d');
const keyboard=new Set(), pointerKeys=new Map(), demoKeys=new Set();
const allKeys=['w','a','s','d','alt','space','shift','control','e','q','r','f','tab','escape'];
const controls=['attack','turn','release','ease','swing','settle','wander','tempo'];
const motionControls=new Set(['attack','turn','release','ease']);
const presets={snappy:[80,70,8,90,5,200,0,600],balanced:[110,90,10,100,6.5,200,0,750],soft:[140,120,20,100,8,300,0,900],reset:[110,90,10,100,6.5,200,0,750]};
let mode='smooth', model='physics', from={x:0,y:0}, to={x:0,y:0}, current={x:0,y:0}, begun=performance.now(), duration=0;
let walkToggled=false;
const phys={angle:0,angularVelocity:0,radius:0,radialVelocity:0,reversal:false};
let last=performance.now(), trace=[], history=[], historyTick=0, demos=null;
let demoKind='turn';
let shown={x:0,y:0};

// V5 mouse and button preview. Only local, browser-visible values are produced.
const aimCanvas=$('aim-stick'), aimCtx=aimCanvas.getContext('2d');
const aimPad=$('aim-pad');
const mouseControlIds=['mouse-sensitivity','mouse-smoothing','mouse-curve','mouse-ads'];
const mouseButtons=new Set();
const mousePointerButtons=new Map();
const mouseAim={drag:null,heldSource:null,dx:0,dy:0,x:0,y:0,vx:0,vy:0,emaX:0,emaY:0,rawX:0,rawY:0,trail:[],lastInput:0,wheel:0,wheelAt:0};
const bindingNames={rt:'RT',lt:'LT',r3:'R3',a:'A',l3:'L3',b:'B',x:'X',y:'Y',lb:'LB',rb:'RB',view:'View',menu:'Menu'};
const keyBindings={space:'a',shift:'l3',control:'b',e:'x',q:'y',r:'lb',f:'rb',tab:'view',escape:'menu'};
function normKey(event){const key=event.key.toLowerCase();return key===' '?'space':key==='ctrl'?'control':key;}
function mouseValue(id){return Number($(id).value);}
function outputButtons(){
 const keys=activeKeys(),outputs=new Set();
 for(const key of keys){if(keyBindings[key])outputs.add(keyBindings[key]);}
 for(const mouseButton of mouseButtons){if(mouseButton==='mouse1')outputs.add('rt');if(mouseButton==='mouse2')outputs.add('lt');if(mouseButton==='mouse3')outputs.add('r3');}
 return outputs;
}
function updateBindings(){
 const active=outputButtons();
 document.querySelectorAll('.binding').forEach(button=>{
   const isActive=active.has(button.dataset.binding);
   button.setAttribute('aria-pressed',String(isActive));
 });
 $('output-label').textContent=active.size?[...active].map(b=>bindingNames[b]).join(' + '):'No controller buttons pressed';
 $('output-led').classList.toggle('on',active.size>0);
 $('lt-value').textContent=(active.has('lt')?255:0)+' / 255';
 $('rt-value').textContent=(active.has('rt')?255:0)+' / 255';
}
function setMouseButton(source,on){if(on)mouseButtons.add(source);else mouseButtons.delete(source);updateBindings();}
function clearExtraInput(){
 mouseButtons.clear();mousePointerButtons.clear();mouseAim.drag=null;mouseAim.heldSource=null;mouseAim.dx=0;mouseAim.dy=0;
 aimPad.dataset.dragging='false';updateBindings();
}
function addMouseDelta(dx,dy,now){
 mouseAim.dx+=clamp(dx,-100,100);mouseAim.dy+=clamp(dy,-100,100);
 mouseAim.lastInput=now;
 $('mouse-state').textContent='Mouse moving';
}
function clampVector(x,y,limit){
 const magnitude=Math.hypot(x,y);
 if(magnitude<=limit||magnitude<1e-9)return {x,y};
 const scale=limit/magnitude;
 return {x:x*scale,y:y*scale};
}
function updateMouseFrame(dt,now){
 const mx=mouseAim.dx,my=mouseAim.dy;mouseAim.dx=0;mouseAim.dy=0;
 const scale=mouseValue('mouse-sensitivity')/42;
 const ads=outputButtons().has('lt')?mouseValue('mouse-ads')/100:1;
 const inputX=mx*scale*ads,inputY=my*scale*ads;
 const magnitude=Math.hypot(inputX,inputY);
 const norm=magnitude>1?1/magnitude:1;
 const radius=Math.min(1,magnitude);
 const curve=mouseValue('mouse-curve')/100;
 const shaped=radius*(1-curve)+radius*radius*curve;
 const shapedX=magnitude>0?inputX*norm*(radius>0?shaped/radius:0):0;
 const shapedY=magnitude>0?inputY*norm*(radius>0?shaped/radius:0):0;

 // Firmware applies an elapsed-time mouse EMA before the bounded stick follower.
 const ms=mouseValue('mouse-smoothing');
 const alpha=ms===0?1:1-Math.exp(-dt/Math.max(1,ms));
 mouseAim.emaX+=alpha*(shapedX-mouseAim.emaX);
 mouseAim.emaY+=alpha*(shapedY-mouseAim.emaY);
 const target=clampVector(mouseAim.emaX,mouseAim.emaY,1);
 mouseAim.rawX=target.x;mouseAim.rawY=target.y;

 const seconds=clamp(dt,0,40)/1000;
 if(seconds>0){
   const targetMagnitude=Math.hypot(target.x,target.y);
   const recentering=targetMagnitude<.0005;
   const speedLimit=recentering?24:20;
   const accelLimit=recentering?480:400;
   const ex=target.x-mouseAim.x,ey=target.y-mouseAim.y;
   const distance=Math.hypot(ex,ey);
   let desiredVx=0,desiredVy=0;
   if(distance>1e-6){
     const speed=Math.min(speedLimit,Math.sqrt(2*accelLimit*distance));
     desiredVx=ex/distance*speed;desiredVy=ey/distance*speed;
   }
   let dv=clampVector(desiredVx-mouseAim.vx,desiredVy-mouseAim.vy,accelLimit*seconds);
   mouseAim.vx+=dv.x;mouseAim.vy+=dv.y;
   const velocity=clampVector(mouseAim.vx,mouseAim.vy,speedLimit);
   mouseAim.vx=velocity.x;mouseAim.vy=velocity.y;

   const oldEx=ex,oldEy=ey;
   mouseAim.x+=mouseAim.vx*seconds;mouseAim.y+=mouseAim.vy*seconds;
   const newEx=target.x-mouseAim.x,newEy=target.y-mouseAim.y;
   if(distance>1e-6&&oldEx*newEx+oldEy*newEy<=0){
     mouseAim.x=target.x;mouseAim.y=target.y;mouseAim.vx=0;mouseAim.vy=0;
   }

   const outputMagnitude=Math.hypot(mouseAim.x,mouseAim.y);
   if(outputMagnitude>1){
     const nx=mouseAim.x/outputMagnitude,ny=mouseAim.y/outputMagnitude;
     mouseAim.x=nx;mouseAim.y=ny;
     const radialVelocity=mouseAim.vx*nx+mouseAim.vy*ny;
     if(radialVelocity>0){
       mouseAim.vx-=radialVelocity*nx;mouseAim.vy-=radialVelocity*ny;
     }
   }
   if(recentering&&Math.hypot(mouseAim.x,mouseAim.y)<.0005&&Math.hypot(mouseAim.vx,mouseAim.vy)<.02){
     mouseAim.x=0;mouseAim.y=0;mouseAim.vx=0;mouseAim.vy=0;
   }
 }
 $('aim-x').textContent=mouseAim.x.toFixed(3);
 $('aim-y').textContent=mouseAim.y.toFixed(3);
 $('aim-mag').textContent=Math.round(Math.hypot(mouseAim.x,mouseAim.y)*100)+'%';
 if(mx===0&&my===0&&now-mouseAim.lastInput>110){$('mouse-state').textContent=mouseAim.drag?'Drag to aim':'No movement';}
 if(now-mouseAim.wheelAt<750){$('wheel-state').textContent=mouseAim.wheel>0?'Scroll up': 'Scroll down';}
 else $('wheel-state').textContent='Idle';
}
function paintAim(now){
 const {w,h,dpr}=resize(aimCanvas);
 aimCtx.setTransform(dpr,0,0,dpr,0,0);aimCtx.clearRect(0,0,w,h);
 const cx=w/2,cy=h/2,r=Math.max(30,Math.min(w,h)*.39);
 for(const size of [1,.65,.33]){aimCtx.beginPath();aimCtx.arc(cx,cy,r*size,0,2*Math.PI);aimCtx.lineWidth=size===1?2:1;aimCtx.strokeStyle=size===1?'#3c5870':'#293c4f';aimCtx.stroke();}
 aimCtx.beginPath();aimCtx.moveTo(cx-r-8,cy);aimCtx.lineTo(cx+r+8,cy);aimCtx.moveTo(cx,cy-r-8);aimCtx.lineTo(cx,cy+r+8);aimCtx.strokeStyle='#304557';aimCtx.setLineDash([4,5]);aimCtx.lineWidth=1;aimCtx.stroke();aimCtx.setLineDash([]);
 const point=(x,y)=>({x:cx+x*r,y:cy+y*r});
 const input=point(mouseAim.rawX,mouseAim.rawY),position=point(mouseAim.x,mouseAim.y);
 if(Math.hypot(mouseAim.rawX,mouseAim.rawY)>.008){aimCtx.beginPath();aimCtx.arc(input.x,input.y,8,0,2*Math.PI);aimCtx.lineWidth=2;aimCtx.strokeStyle='#f3c77f';aimCtx.stroke();}
 mouseAim.trail.push({x:position.x,y:position.y,t:now});mouseAim.trail=mouseAim.trail.filter(p=>now-p.t<700).slice(-65);
 for(let i=1;i<mouseAim.trail.length;i++){const a=mouseAim.trail[i-1],b=mouseAim.trail[i],opacity=Math.max(0,1-(now-b.t)/700)*.65;aimCtx.strokeStyle='rgba(130,183,255,'+opacity+')';aimCtx.lineWidth=2;aimCtx.beginPath();aimCtx.moveTo(a.x,a.y);aimCtx.lineTo(b.x,b.y);aimCtx.stroke();}
 aimCtx.beginPath();aimCtx.moveTo(cx,cy);aimCtx.lineTo(position.x,position.y);aimCtx.lineWidth=2;aimCtx.strokeStyle='rgba(130,183,255,.38)';aimCtx.stroke();
 aimCtx.beginPath();aimCtx.arc(position.x,position.y,10,0,2*Math.PI);aimCtx.fillStyle='#82b7ff';aimCtx.shadowColor='#82b7ff';aimCtx.shadowBlur=16;aimCtx.fill();aimCtx.shadowBlur=0;
 aimCtx.beginPath();aimCtx.arc(position.x,position.y,2.6,0,2*Math.PI);aimCtx.fillStyle='#162333';aimCtx.fill();
 aimCtx.textAlign='center';aimCtx.font='600 11px system-ui';aimCtx.fillStyle='#728ba1';aimCtx.fillText('Y-',cx,cy-r-10);aimCtx.fillText('Y+',cx,cy+r+17);
}
mouseControlIds.forEach(id=>$(id).addEventListener('input',()=>{
 const value=mouseValue(id);
 $(id+'out').textContent=id==='mouse-sensitivity'?value.toFixed(1)+'x':
 id==='mouse-smoothing'?value+' ms':value+'%';
}));
aimPad.addEventListener('pointerdown',event=>{
 if(event.pointerType==='mouse'&&![0,1,2].includes(event.button))return;
 event.preventDefault();aimPad.focus({preventScroll:true});
 aimPad.setPointerCapture(event.pointerId);
 mouseAim.drag={id:event.pointerId,x:event.clientX,y:event.clientY};
 if(event.pointerType==='mouse'){
   const source=['mouse1','mouse3','mouse2'][event.button];
   mouseAim.heldSource=source;setMouseButton(source,true);
 }
 aimPad.dataset.dragging='true';$('mouse-state').textContent='Drag to aim';
});
aimPad.addEventListener('pointermove',event=>{
 if(!mouseAim.drag||mouseAim.drag.id!==event.pointerId)return;
 const dx=event.clientX-mouseAim.drag.x,dy=event.clientY-mouseAim.drag.y;
 mouseAim.drag.x=event.clientX;mouseAim.drag.y=event.clientY;
 if(dx||dy)addMouseDelta(dx,dy,performance.now());
});
function stopAim(event){if(mouseAim.drag?.id!==event.pointerId)return;mouseAim.drag=null;if(mouseAim.heldSource){setMouseButton(mouseAim.heldSource,false);mouseAim.heldSource=null;}aimPad.dataset.dragging='false';}
aimPad.addEventListener('pointerup',stopAim);
aimPad.addEventListener('pointercancel',stopAim);
aimPad.addEventListener('lostpointercapture',stopAim);
aimPad.addEventListener('contextmenu',event=>event.preventDefault());
aimPad.addEventListener('wheel',event=>{event.preventDefault();mouseAim.wheel=event.deltaY<0?1:-1;mouseAim.wheelAt=performance.now();},{passive:false});
const heldBindings=new Map();
document.querySelectorAll('.binding').forEach(button=>{
 button.addEventListener('pointerdown',event=>{
   if(event.pointerType==='mouse'&&event.button!==0)return;
   event.preventDefault();button.setPointerCapture(event.pointerId);
   const source=button.dataset.source;
   heldBindings.set(event.pointerId,source);
   if(source.startsWith('mouse'))setMouseButton(source,true);
   else changeKey(source,true,'pointer',event.pointerId);
 });
 const release=event=>{
   if(!heldBindings.has(event.pointerId))return;
   const source=heldBindings.get(event.pointerId);
   heldBindings.delete(event.pointerId);
   if(source.startsWith('mouse'))setMouseButton(source,false);
   else changeKey(source,false,'pointer',event.pointerId);
 };
 button.addEventListener('pointerup',release);
 button.addEventListener('pointercancel',release);
 button.addEventListener('lostpointercapture',release);
 button.addEventListener('contextmenu',event=>event.preventDefault());
});

// Variation is layered after the nominal motion model, matching firmware semantics.
let rng=0x7bdfbf91;
let variation={angle:0,goal:0,lastUpdate:performance.now(),nextGoalAt:0,
  moveAt:0,moveOffset:0,moveNumber:0,radiusBase:1,radius:1,radiusGoal:0,
  nextRadiusGoalAt:0,walkLast:false,activeLast:false};
function random01(){rng ^= rng << 13; rng ^= rng >>> 17; rng ^= rng << 5;return (rng>>>0)/4294967296;}
function radialBounds(walk){
  let low=value(walk?'walk-min':'run-min')/100;
  let high=value(walk?'walk-max':'run-max')/100;
  if(high<low)[low,high]=[high,low];
  return [clamp(low,.01,1),clamp(high,.01,1)];
}
function sampleRadius(walk,resetCurrent=false){
  const [low,high]=radialBounds(walk);
  variation.radiusBase=walk
    ? clamp(value('walk-percent')/100,low,high)
    : high;
  if(resetCurrent||!variation.activeLast)variation.radius=variation.radiusBase;
  variation.radiusGoal=0;
  variation.nextRadiusGoalAt=0;
  variation.walkLast=walk;
}
function newMoveVariation(now){
  if(len(to)<.006)return;
  const strength=value('swing');
  const sign=random01()<.5?-1:1;
  variation.moveOffset=sign*strength*(.35+.65*random01());
  variation.moveAt=now;
  variation.moveNumber++;
  variation.nextGoalAt=0;
  sampleRadius(walkToggled||activeKeys().has('alt'),!variation.activeLast);
  variation.activeLast=true;
  $('variationstatus').textContent='Move '+variation.moveNumber+' · opening '+(variation.moveOffset>=0?'+':'')+variation.moveOffset.toFixed(2)+'° · radius '+(variation.radiusBase*100).toFixed(1)+'%';
}
function newSample(){
  rng=(Math.random()*4294967295)>>>0||1;
  variation.goal=(random01()*2-1)*value('wander');
  variation.nextGoalAt=performance.now()+value('tempo');
  if(len(to)>.006)newMoveVariation(performance.now());
}
const clamp=(v,a,b)=>Math.max(a,Math.min(b,v));
const lerp=(a,b,t)=>a+(b-a)*t;
const len=v=>Math.hypot(v.x,v.y);
function activeKeys(){return new Set([...keyboard,...pointerKeys.values(),...demoKeys]);}
function targetFrom(keys){
  const x=Number(keys.has('d'))-Number(keys.has('a'));
  const y=Number(keys.has('s'))-Number(keys.has('w'));
  const l=Math.hypot(x,y);
  const walk=walkToggled||keys.has('alt');
  const scale=mode==='instant'&&walk?value('walk-percent')/100:1;
  return l?{x:x/l*scale,y:y/l*scale}:{x:0,y:0};
}
function inputLabel(keys){const parts=['w','a','s','d'].filter(k=>keys.has(k)).map(k=>k.toUpperCase());return parts.length?parts.join(' + ')+((walkToggled||keys.has('alt'))?' · walk':''):'No input';}
function interpolate(start,end,p){
 const a=len(start), b=len(end);
 // Heading follows a normalized blend: preserves magnitude while turning.
 // Opposite directions go through center; no arbitrary spin is introduced.
 if(a>1e-5&&b>1e-5){
   const s={x:start.x/a,y:start.y/a}, e={x:end.x/b,y:end.y/b};
   const dot=s.x*e.x+s.y*e.y;
   if(dot>-0.9999){
     const x=lerp(s.x,e.x,p),y=lerp(s.y,e.y,p), mag=Math.hypot(x,y);
     if(mag>1e-6){const radius=lerp(a,b,p);return{x:radius*x/mag,y:radius*y/mag};}
   }
 }
 return{x:lerp(start.x,end.x,p),y:lerp(start.y,end.y,p)};
}
function value(id){return Number($(id).value);}
function displayVariation(now,base){
 const elapsed=clamp(now-variation.lastUpdate,0,100);
 variation.lastUpdate=now;
 if(mode==='instant'){
   variation.angle=0;variation.nextGoalAt=0;variation.nextRadiusGoalAt=0;
   return {...base};
 }
 const targetActive=len(to)>=.006;
 if(len(base)<.006&&!targetActive){
   variation.angle=0;variation.nextGoalAt=0;variation.nextRadiusGoalAt=0;
   variation.radiusGoal=0;variation.activeLast=false;
   return {...base};
 }

 const drift=value('wander');
 if(targetActive&&drift>0){
   if(variation.nextGoalAt===0||now>=variation.nextGoalAt){
     variation.goal=(random01()*2-1)*drift;
     variation.nextGoalAt=now+value('tempo');
   }
 }else{
   variation.goal=0;
   variation.nextGoalAt=0;
 }

 const age=Math.max(0,now-variation.moveAt);
 const settle=Math.max(100,value('settle'));
 const opening=targetActive?variation.moveOffset*Math.exp(-3*age/settle):0;
 const desired=opening+variation.goal;
 const responsiveness=1-Math.exp(-elapsed/42);
 variation.angle=lerp(variation.angle,desired,responsiveness);

 if(targetActive){
   const walk=walkToggled||activeKeys().has('alt');
   const [low,high]=radialBounds(walk);
   const radialDrift=value('radius-wander')/100;
   if(walk&&radialDrift>0&&(variation.nextRadiusGoalAt===0||now>=variation.nextRadiusGoalAt)){
     variation.radiusGoal=(random01()*2-1)*radialDrift;
     variation.nextRadiusGoalAt=now+value('radius-tempo');
   }else if(!walk||radialDrift===0){
     variation.radiusGoal=0;
     variation.nextRadiusGoalAt=0;
   }
   const desiredRadius=clamp(variation.radiusBase+variation.radiusGoal,low,high);
   variation.radius=lerp(variation.radius,desiredRadius,1-Math.exp(-elapsed/160));
 }else{
   variation.radiusGoal=0;
   variation.nextRadiusGoalAt=0;
 }

 const scaled={x:base.x*variation.radius,y:base.y*variation.radius};
 const radians=variation.angle*Math.PI/180;
 const cos=Math.cos(radians),sin=Math.sin(radians);
 let x=scaled.x*cos-scaled.y*sin,y=scaled.x*sin+scaled.y*cos;
 if(Math.abs(to.x)>.01&&x*to.x<0)x=0;
 if(Math.abs(to.y)>.01&&y*to.y<0)y=0;
 return {x,y};
}
function sample(now){
 if(duration<=0)return {...to};
 const t=clamp((now-begun)/duration,0,1);
 const smooth=t*t*(3-2*t),p=lerp(t,smooth,value('ease')/100);
 return interpolate(from,to,p);
}

function wrapAngle(r){return Math.atan2(Math.sin(r),Math.cos(r));}
function physicsInit(v){
  phys.radius=len(v);
  if(phys.radius>.0001)phys.angle=Math.atan2(v.y,v.x);
  phys.angularVelocity=0;phys.radialVelocity=0;phys.reversal=false;
}
function approach(current,target,maxDelta){
 const delta=target-current;
 return delta>maxDelta?current+maxDelta:delta<-maxDelta?current-maxDelta:target;
}
function stoppingSpeed(distance,acceleration,limit){
 return distance<=0?0:Math.min(limit,Math.sqrt(2*acceleration*distance));
}
function physicsStep(dt){
  const seconds=clamp(dt,0,40)/1000;
  if(seconds<=0)return current;
  const wantedRadius=len(to);
  const desiredAngle=wantedRadius>.0001?Math.atan2(to.y,to.x):phys.angle;
  if(phys.radius<.001&&wantedRadius>.001&&!phys.reversal){
    phys.angle=desiredAngle;phys.angularVelocity=0;
  }
  const error=wrapAngle(desiredAngle-phys.angle);
  if(!phys.reversal&&wantedRadius>.001&&phys.radius>.015&&Math.abs(error)>2.45){
    phys.reversal=true;
  }
  if(phys.reversal&&Math.abs(error)<.80)phys.reversal=false;

  let radiusGoal=phys.reversal?0:wantedRadius;
  if(phys.reversal&&phys.radius<.006&&Math.abs(phys.radialVelocity)<.20){
    phys.radius=0;phys.radialVelocity=0;phys.angle=desiredAngle;
    phys.angularVelocity=0;phys.reversal=false;
    current={x:0,y:0};return current;
  }

  const response=Math.max(.015,value('spring-response')/1000);
  const angularLimit=value('rotation-rate')*Math.PI/180;
  const radialLimit=value('radial-speed');
  const angularAccel=3*angularLimit/response;
  const radialAccel=3*radialLimit/response;

  if(!phys.reversal&&wantedRadius>.0001){
    const angularError=wrapAngle(desiredAngle-phys.angle);
    const direction=angularError<0?-1:1;
    const desiredSpeed=direction*stoppingSpeed(Math.abs(angularError),angularAccel,angularLimit);
    phys.angularVelocity=approach(phys.angularVelocity,desiredSpeed,angularAccel*seconds);
    const delta=phys.angularVelocity*seconds;
    if(Math.abs(delta)>=Math.abs(angularError)||(Math.abs(angularError)>1e-5&&(delta>0)!==(angularError>0))){
      phys.angle=desiredAngle;phys.angularVelocity=0;
    }else phys.angle=wrapAngle(phys.angle+delta);
  }else{
    phys.angularVelocity=approach(phys.angularVelocity,0,angularAccel*seconds);
  }

  const radialError=radiusGoal-phys.radius;
  const radialDirection=radialError<0?-1:1;
  const desiredRadialSpeed=radialDirection*stoppingSpeed(Math.abs(radialError),radialAccel,radialLimit);
  phys.radialVelocity=approach(phys.radialVelocity,desiredRadialSpeed,radialAccel*seconds);
  const radialDelta=phys.radialVelocity*seconds;
  if(Math.abs(radialDelta)>=Math.abs(radialError)||(Math.abs(radialError)>1e-5&&(radialDelta>0)!==(radialError>0))){
    phys.radius=radiusGoal;phys.radialVelocity=0;
  }else phys.radius=clamp(phys.radius+radialDelta,0,1);

  if(wantedRadius<.0001&&phys.radius<.001&&Math.abs(phys.radialVelocity)<.05){
    phys.radius=0;phys.radialVelocity=0;
  }
  current={x:Math.cos(phys.angle)*phys.radius,y:Math.sin(phys.angle)*phys.radius};
  return current;
}
function nominalMotion(now,dt){
  if(mode==='instant')return {...to};
  return model==='physics'?physicsStep(dt):sample(now);
}
function keepRequestedHemisphere(vector,target){
  if(len(target)<.0001)return vector;
  let {x,y}=vector;
  if(target.x>.0001)x=Math.max(0,x);
  else if(target.x<-.0001)x=Math.min(0,x);
  if(target.y>.0001)y=Math.max(0,y);
  else if(target.y<-.0001)y=Math.min(0,y);
  return {x,y};
}
function retarget(now){
 const keys=activeKeys(),target=targetFrom(keys);
 const walk=walkToggled||keys.has('alt');
 const sameTarget=Math.abs(target.x-to.x)<1e-8&&Math.abs(target.y-to.y)<1e-8;
 if(sameTarget){
   if(mode==='smooth'&&len(target)>.006&&walk!==variation.walkLast){
     sampleRadius(walk,false);
     variation.activeLast=true;
     $('variationstatus').textContent='Walk/run change · new radius '+(variation.radiusBase*100).toFixed(1)+'%';
   }
   variation.walkLast=walk;
   return;
 }
 current=mode==='instant'?{...to}:(model==='physics'?{...current}:sample(now));from={...current};to=target;begun=now;
 const a=len(from),b=len(to);
 duration=mode==='instant'?0:(b<1e-5?value('release'):a<1e-5?value('attack'):value('turn'));
 if(duration===0){current={...to};physicsInit(current);}
 if(len(to)>.006)newMoveVariation(now);
 else $('variationstatus').textContent='Released · angle and radius returning continuously';
 trace=[];
}
function clearDemo(){if(demos){demos=null;demoKeys.clear();$('phase').textContent='Idle';$('demo').textContent='▶ W → W+D → D';$('reverse-demo').textContent='↔ W → S reversal';}}
function changeKey(key,down,source='keyboard',pointerId){if(!allKeys.includes(key))return;
 if(source!=='demo')clearDemo();
 if(source==='keyboard'){if(down)keyboard.add(key);else keyboard.delete(key);}
 else if(source==='pointer'){if(down)pointerKeys.set(pointerId,key);else pointerKeys.delete(pointerId);}
 updateButtons();retarget(performance.now());}
function updateButtons(){const keys=activeKeys();document.querySelectorAll('.key').forEach(b=>{b.dataset.down=String(keys.has(b.dataset.key));b.setAttribute('aria-pressed',String(keys.has(b.dataset.key)));});$('intent').textContent=inputLabel(keys);updateBindings();}
window.addEventListener('keydown',e=>{
 const k=normKey(e);
 if(!allKeys.includes(k)||e.metaKey||(e.altKey&&k!=='alt'&&!['w','a','s','d'].includes(k)))return;
 if(e.ctrlKey&&k!=='control')return; // Browser shortcuts remain available.
 if(((e.target?.tagName==='INPUT'&&e.target.type!=='range')||['TEXTAREA','SELECT'].includes(e.target?.tagName))|| (e.target?.tagName==='BUTTON'&&['space','tab','escape'].includes(k)))return;
 // Keep Tab available for accessibility and normal browser focus order.
 if(k==='tab')return;
 if(!e.repeat){e.preventDefault();changeKey(k,true);}
});
window.addEventListener('keyup',e=>{
 const k=normKey(e);
 if(allKeys.includes(k)&&keyboard.has(k)){
   if(k!=='tab')e.preventDefault();
   changeKey(k,false);
 }
});
window.addEventListener('blur',()=>{keyboard.clear();pointerKeys.clear();heldBindings.clear();clearExtraInput();clearDemo();updateButtons();retarget(performance.now());});
document.addEventListener('visibilitychange',()=>{if(document.hidden){keyboard.clear();pointerKeys.clear();heldBindings.clear();clearExtraInput();clearDemo();updateButtons();retarget(performance.now());}});
document.querySelectorAll('.key').forEach(b=>{
 b.addEventListener('pointerdown',e=>{if(e.pointerType==='mouse'&&e.button!==0)return;e.preventDefault();b.setPointerCapture(e.pointerId);changeKey(b.dataset.key,true,'pointer',e.pointerId);});
 const release=e=>{if(pointerKeys.has(e.pointerId))changeKey(b.dataset.key,false,'pointer',e.pointerId);};
 b.addEventListener('pointerup',release);b.addEventListener('pointercancel',release);b.addEventListener('lostpointercapture',release);
 b.addEventListener('contextmenu',e=>e.preventDefault());
});
function modeSet(m){
 const now=performance.now();mode=m;variation.lastUpdate=now;
 $('instant').setAttribute('aria-pressed',String(m==='instant'));
 $('smooth').setAttribute('aria-pressed',String(m==='smooth'));
 current=model==='physics'?{...current}:sample(now);
 from={...current};begun=now;
 duration=m==='instant'?0:value(len(to)===0?'release':len(from)<1e-5?'attack':'turn');
 if(m==='instant')current={...to};
 physicsInit(current);trace=[];
}
$('instant').addEventListener('click',()=>modeSet('instant'));$('smooth').addEventListener('click',()=>modeSet('smooth'));
function modelSet(next){
 const now=performance.now();
 current=model==='physics'?{...current}:sample(now);
 model=next;physicsInit(current);from={...current};begun=now;
 duration=value(len(to)<.001?'release':len(from)<.001?'attack':'turn');
 $('arc-model').setAttribute('aria-pressed',String(model==='arc'));
 $('physics-model').setAttribute('aria-pressed',String(model==='physics'));
 $('physics-tuner').hidden=model!=='physics';
 $('model-label').textContent=model==='physics'?'Continuous steering':'Timed arc';
 $('model-help').textContent=model==='physics'
  ?'Speed-limited steering accelerates and brakes continuously. Opposite directions pass through center.'
  :'Timed arc completes each press or turn within its configured duration.';
 trace=[];
}
$('arc-model').addEventListener('click',()=>modelSet('arc'));
$('physics-model').addEventListener('click',()=>modelSet('physics'));
for(const id of ['rotation-rate','spring-response','radial-speed','walk-percent']){
 $(id).addEventListener('input',()=>{
   const n=value(id);
   $(id+'out').textContent=id==='rotation-rate'?n+'°/s':id==='spring-response'?n+' ms':id==='radial-speed'?n.toFixed(1)+'×/s':n+'%';
   if(id==='walk-percent'){
     const baseline=clamp(n,value('walk-min'),value('walk-max'));
     if(baseline!==n){$(id).value=baseline;$(id+'out').textContent=baseline+'%';}
     if(len(to)>.006)sampleRadius(walkToggled||activeKeys().has('alt'),false);
     retarget(performance.now());
   }
 });
}
function bindRadialPair(minId,maxId){
 const sync=changedMin=>{
   let min=value(minId),max=value(maxId);
   if(min>max){
     if(changedMin){max=min;$(maxId).value=max;}
     else{min=max;$(minId).value=min;}
   }
   $(minId+'out').textContent=min+'%';
   $(maxId+'out').textContent=max+'%';
   if(minId==='walk-min'){
     const baseline=clamp(value('walk-percent'),min,max);
     $('walk-percent').value=baseline;
     $('walk-percentout').textContent=baseline+'%';
   }
   const walk=walkToggled||activeKeys().has('alt');
   const [low,high]=radialBounds(walk);
   variation.radiusBase=walk
     ? clamp(value('walk-percent')/100,low,high)
     : high;
   variation.radius=clamp(variation.radius,low,high);
 };
 $(minId).addEventListener('input',()=>sync(true));
 $(maxId).addEventListener('input',()=>sync(false));
}
bindRadialPair('run-min','run-max');
bindRadialPair('walk-min','walk-max');
$('radius-wander').addEventListener('input',()=>{$('radius-wanderout').textContent=value('radius-wander').toFixed(2)+'%';});
$('radius-tempo').addEventListener('input',()=>{$('radius-tempoout').textContent=value('radius-tempo')+' ms';});
$('walk-toggle').addEventListener('click',()=>{
 walkToggled=!walkToggled;
 $('walk-toggle').setAttribute('aria-pressed',String(walkToggled));
 $('walk-toggle').textContent=walkToggled?'Walk · On':'Walk · Off';
 updateButtons();retarget(performance.now());
});
controls.forEach(id=>$(id).addEventListener('input',()=>{
 const n=value(id);
 $(id+'out').textContent=(id==='wander'?n.toFixed(2):id==='swing'?n.toFixed(1):n)+(id==='ease'?'%':id==='wander'||id==='swing'?'°':' ms');
 if(mode==='smooth'&&motionControls.has(id)){
   current=sample(performance.now());from={...current};begun=performance.now();
   const a=len(from),b=len(to);duration=b<1e-5?value('release'):a<1e-5?value('attack'):value('turn');
 }
}));
document.querySelectorAll('[data-preset]').forEach(btn=>btn.addEventListener('click',()=>{const vals=presets[btn.dataset.preset];controls.forEach((id,i)=>{$(id).value=vals[i];$(id).dispatchEvent(new Event('input'));});modeSet('smooth');}));
$('newvariation').addEventListener('click',()=>newSample());
function startDemo(kind){
 if(demos){clearDemo();retarget(performance.now());return;}
 demoKind=kind;
 keyboard.clear();pointerKeys.clear();demoKeys.clear();
 demos={start:performance.now(),step:-1};
 $(kind==='turn'?'demo':'reverse-demo').textContent='■ Stop demo';
 updateButtons();retarget(performance.now());
}
$('demo').addEventListener('click',()=>startDemo('turn'));
$('reverse-demo').addEventListener('click',()=>startDemo('reverse'));
function demoFrame(now){if(!demos)return;
 const stages=demoKind==='turn'?
 [{keys:['w'],ms:680,label:'W · forward'},{keys:['w','d'],ms:780,label:'W + D · diagonal'},{keys:['d'],ms:680,label:'D · right'},{keys:[],ms:550,label:'Release'}]:
 [{keys:['w'],ms:950,label:'W · forward'},{keys:['s'],ms:1150,label:'S · reverse through center'},{keys:[],ms:550,label:'Release'}];let elapsed=now-demos.start,offset=0,step=stages.length;
 for(let i=0;i<stages.length;i++){offset+=stages[i].ms;if(elapsed<offset){step=i;break;}}
 if(step>=stages.length){clearDemo();retarget(now);return;}
 if(step!==demos.step){demos.step=step;demoKeys.clear();stages[step].keys.forEach(k=>demoKeys.add(k));$('phase').textContent=stages[step].label;updateButtons();retarget(now);}}
function resize(c){const b=c.getBoundingClientRect();const dpr=Math.min(devicePixelRatio||1,2);const w=Math.max(1,Math.floor(b.width*dpr)),h=Math.max(1,Math.floor(b.height*dpr));if(c.width!==w||c.height!==h){c.width=w;c.height=h;}return{w:b.width,h:b.height,dpr};}
function round(v){return Number(v.toFixed(4));}
function paintStick(now){const {w,h,dpr}=resize(canvas);ctx.setTransform(dpr,0,0,dpr,0,0);ctx.clearRect(0,0,w,h);const cx=w/2,cy=h/2,r=Math.min(h*.40,w*.28);
 const ring=(rad,color,width=1,dash=[])=>{ctx.beginPath();ctx.arc(cx,cy,rad,0,Math.PI*2);ctx.setLineDash(dash);ctx.strokeStyle=color;ctx.lineWidth=width;ctx.stroke();ctx.setLineDash([]);};
 ring(r,'#455c73',1.7);ring(r*.66,'#283b4d',1,[3,6]);ring(r*.33,'#283b4d',1,[3,6]);
 ctx.strokeStyle='#344658';ctx.lineWidth=1;ctx.setLineDash([4,6]);ctx.beginPath();ctx.moveTo(cx-r-17,cy);ctx.lineTo(cx+r+17,cy);ctx.moveTo(cx,cy-r-17);ctx.lineTo(cx,cy+r+17);ctx.stroke();ctx.setLineDash([]);
 ctx.font='700 11px system-ui';ctx.fillStyle='#758ba0';ctx.textAlign='center';ctx.fillText('W',cx,cy-r-24);ctx.fillText('S',cx,cy+r+31);ctx.fillText('A',cx-r-27,cy+4);ctx.fillText('D',cx+r+27,cy+4);
 const px=v=>cx+v.x*r,py=v=>cy+v.y*r;
 if(len(to)>.005){const requested=mode==='smooth'?{x:to.x*variation.radiusBase,y:to.y*variation.radiusBase}:to;ctx.beginPath();ctx.arc(px(requested),py(requested),9,0,Math.PI*2);ctx.strokeStyle='#88baff';ctx.lineWidth=2;ctx.stroke();ctx.beginPath();ctx.arc(px(requested),py(requested),2,0,Math.PI*2);ctx.fillStyle='#88baff';ctx.fill();}
 if(len(current)>.005){ctx.beginPath();ctx.arc(px(current),py(current),6,0,Math.PI*2);ctx.lineWidth=1.6;ctx.strokeStyle='#f3c77f';ctx.stroke();}
 trace.push({x:shown.x,y:shown.y,at:now});trace=trace.filter(a=>now-a.at<650).slice(-85);
 if(trace.length>1){for(let i=1;i<trace.length;i++){const a=trace[i-1],b=trace[i];const f=clamp(1-(now-b.at)/650,0,1);ctx.strokeStyle=`rgba(123,223,191,${f*.55})`;ctx.lineWidth=2.3;ctx.beginPath();ctx.moveTo(px(a),py(a));ctx.lineTo(px(b),py(b));ctx.stroke();}}
 ctx.beginPath();ctx.moveTo(cx,cy);ctx.lineTo(px(shown),py(shown));ctx.strokeStyle='rgba(123,223,191,.3)';ctx.lineWidth=2;ctx.stroke();
 ctx.beginPath();ctx.arc(px(shown),py(shown),12,0,Math.PI*2);ctx.fillStyle='#7bdfbf';ctx.shadowColor='#7bdfbf';ctx.shadowBlur=18;ctx.fill();ctx.shadowBlur=0;ctx.beginPath();ctx.arc(px(shown),py(shown),3.5,0,Math.PI*2);ctx.fillStyle='#12352c';ctx.fill();
}
function paintHistory(){const {w,h,dpr}=resize(graph);gctx.setTransform(dpr,0,0,dpr,0,0);gctx.clearRect(0,0,w,h);const mid=h/2,scale=h*.42;
 gctx.lineWidth=1;gctx.strokeStyle='#2d3c4d';gctx.beginPath();for(const v of [-1,0,1]){let yy=mid-v*scale;gctx.moveTo(0,yy);gctx.lineTo(w,yy)}gctx.stroke();
 if(history.length<2)return;
 for(const [key,color] of [['x','#82b7ff'],['y','#7bdfbf']]){gctx.strokeStyle=color;gctx.lineWidth=2;gctx.beginPath();history.forEach((a,i)=>{const px=i/(history.length-1)*w,py=mid-a[key]*scale;if(i===0)gctx.moveTo(px,py);else gctx.lineTo(px,py);});gctx.stroke();}
 gctx.font='11px system-ui';gctx.textAlign='left';gctx.fillStyle='#86baff';gctx.fillText('X',8,12);gctx.fillStyle='#7bdfbf';gctx.fillText('Y',26,12);
}
function paintReadout(){
 const a=len(shown);$('deflection').textContent=Math.round(a*100)+'%';
 $('output-xy').textContent=(shown.x>=0?'+':'')+shown.x.toFixed(3)+' / '+(shown.y>=0?'+':'')+shown.y.toFixed(3);
 $('target-strength').textContent=Math.round((mode==='smooth'&&len(to)>.005?variation.radiusBase:len(to))*100)+'%';
 const difference=len(to)<.005||a<.005?null:Math.acos(clamp((shown.x*to.x+shown.y*to.y)/(a*len(to)),-1,1))*180/Math.PI;
 $('angle-error').textContent=difference===null?'—':difference.toFixed(2)+'°';
 $('motion-phase').textContent=len(to)<.005?(a<.006?'Centered':'Returning'):(a<.02?'Pressing':phys.reversal&&model==='physics'?'Reversing':a<len(to)-.04?'Pressing':difference!==null&&difference>2?'Turning':'Holding');
 if(a<.006){$('angle').textContent='—';$('targetangle').textContent='—';$('direction').textContent='Center';return;}
 const deg=(Math.atan2(shown.x,-shown.y)*180/Math.PI+360)%360;
 const targetDeg=(Math.atan2(to.x,-to.y)*180/Math.PI+360)%360;
 $('angle').textContent=deg.toFixed(2)+'°';
 $('targetangle').textContent=len(to)<.006?'Center':targetDeg.toFixed(2)+'°';
 const dirs=['Forward','Fwd-right','Right','Back-right','Backward','Back-left','Left','Fwd-left'];$('direction').textContent=dirs[Math.round(deg/45)%8];}
function frame(now){const frameMs=clamp(now-last,0,50);demoFrame(now);current=nominalMotion(now,frameMs);shown=keepRequestedHemisphere(displayVariation(now,current),to);updateMouseFrame(frameMs,now);last=now;
 if(now-historyTick>=20){history.push({x:round(shown.x),y:round(shown.y)});if(history.length>150)history.shift();historyTick=now;}
 paintStick(now);paintAim(now);paintHistory();paintReadout();requestAnimationFrame(frame);}
// Integration with the desktop shell. Only supported tuning fields are
// transferred; browser keyboard/mouse/pointer input itself never leaves the lab.
const supportedTuning = {
  attack: "wasd_attack_ms",
  release: "wasd_release_ms",
  "walk-percent": "walk_percent",
  "mouse-smoothing": "mouse_smoothing_ms",
  "mouse-curve": "mouse_curve_strength",
  "mouse-ads": "ads_percent",
  turn: "wasd_turn_ms",
  ease: "wasd_ease_percent",
  "rotation-rate": "wasd_rotation_dps",
  "spring-response": "wasd_spring_response_ms",
  "radial-speed": "wasd_radial_speed_x100",
  swing: "wasd_opening_variation_x100",
  settle: "wasd_settle_ms",
  wander: "wasd_held_drift_x100",
  tempo: "wasd_variation_pace_ms",
  "run-min": "wasd_normal_min_percent",
  "run-max": "wasd_normal_max_percent",
  "walk-min": "wasd_walk_min_percent",
  "walk-max": "wasd_walk_max_percent",
  "radius-wander": "wasd_held_radius_drift_x100",
  "radius-tempo": "wasd_radius_variation_pace_ms"
};
const hundredScaleControls=new Set(["radial-speed","swing","wander","radius-wander"]);
window.addEventListener("message", event => {
  if (event.source !== window.parent || event.origin !== window.location.origin) return;
  const message = event.data;
  if (!message || typeof message.type !== "string") return;
  if (message.type === "lab-load-profile" && message.profile) {
    const p = message.profile;
    for (const [id, key] of Object.entries(supportedTuning)) {
      const control = $(id);
      if (!control || !Number.isFinite(Number(p[key]))) continue;
      const requested = Number(p[key]) / (hundredScaleControls.has(id) ? 100 : 1);
      control.value = Math.max(Number(control.min), Math.min(Number(control.max), requested));
      control.dispatchEvent(new Event("input", { bubbles: true }));
    }
    modelSet(p.wasd_model === 1 ? "physics" : "arc");
    modeSet(p.wasd_smoothing ? "smooth" : "instant");
  } else if (message.type === "lab-export") {
    const tuning = {};
    for (const [id, key] of Object.entries(supportedTuning)) {
      tuning[key] = Number($(id).value) * (hundredScaleControls.has(id) ? 100 : 1);
    }
    tuning.wasd_model = model === "physics" ? 1 : 0;
    window.parent.postMessage({ type: "lab-compatible-tuning", tuning },
                              window.location.origin);
  }
});
// Offline preview preferences survive app restarts. When a bridge profile is
// loaded, device-backed values replace the matching preview controls.
const previewPreferenceIds = ["swing", "settle", "wander", "tempo",
  "run-min", "run-max", "walk-min", "walk-max", "radius-wander", "radius-tempo"];
const previewStorageKey = "kbm-input-lab-preview-v2";
try {
  const saved = JSON.parse(localStorage.getItem(previewStorageKey) || "null");
  if (saved && typeof saved === "object") {
    for (const id of previewPreferenceIds) {
      const control = $(id);
      const requested = Number(saved[id]);
      if (!control || !Number.isFinite(requested)) continue;
      control.value = String(Math.max(Number(control.min),
                         Math.min(Number(control.max), requested)));
      control.dispatchEvent(new Event("input", { bubbles: true }));
    }
  }
} catch (_) { /* restricted storage must never disable simulator input */ }
for (const id of previewPreferenceIds) {
  $(id).addEventListener("input", () => {
    try {
      const data = Object.fromEntries(previewPreferenceIds.map(key => [key, Number($(key).value)]));
      localStorage.setItem(previewStorageKey, JSON.stringify(data));
    } catch (_) { /* preferences are optional */ }
  });
}
updateButtons();updateBindings();requestAnimationFrame(frame);
})();
