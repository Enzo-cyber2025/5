// =====================================================================
// F1 3GHz — CFD : jogo completo e jogável no navegador (= base do .exe)
//  · Física de condução estilo Assetto Corsa (bicycle model + Pacejka,
//    transferência de carga, TC/ABS, diferencial por distribuição de força)
//  · Colisão estilo BeamNG (rede de nós/vigas soft-body deformável)
//  · CFD em tempo real (mapa OpenFOAM/CFDOF + partículas de ar + esteira)
//  · Visual "path tracing" UE5 (GI por imagem de ambiente, reflexos físicos,
//    sombras suaves, clearcoat) — projeto Unreal em unreal/ + Blender em blender/
//  · Pistas e carros reais modelados à mão (data.js, carModel.js)
// =====================================================================
import * as THREE from 'three';
import { RoomEnvironment } from 'three/addons/environments/RoomEnvironment.js';
import { GLTFLoader } from 'three/addons/loaders/GLTFLoader.js';
import { OBJLoader } from 'three/addons/loaders/OBJLoader.js';
import { CARS, TRACKS } from './data.js';
import { buildCar, bodyNodesFor } from './carModel.js';
import { buildTrack, findNearest, sampleAtArc } from './trackBuilder.js';
import { BeamNGModel } from './beamng.js';
import { computeAero, CFDParticles } from './cfd.js';

const el = id => document.getElementById(id);
const clamp = THREE.MathUtils.clamp;
const lerp = THREE.MathUtils.lerp;
const DEG = Math.PI/180;

// ---------------- seleção / estado ----------------
let selectedCat = 'F1';
let selectedCar = CARS[0];
let selectedTrack = TRACKS[0];
let modRoot = null, modSpec = null, modFileName = '';
let state = 'garage'; // garage | countdown | racing | paused | finished
let settings = { laps:5, tire:'soft', tc:true, abs:true, brakeBias:0.55, wingAdj:0,
                 path:true, cfd:true, beam:false, quality:'high', time:'day', idealLine:true };
const TIRE_COMPOUNDS = {
  soft:{mu:1.08, temp:105, wear:1.4, label:'Macio'}, medium:{mu:1.0, temp:98, wear:1.0, label:'Médio'},
  hard:{mu:0.94, temp:90, wear:0.6, label:'Duro'}, inter:{mu:0.82, temp:78, wear:1.1, label:'Intermediário'}
};

// ---------------- cena base ----------------
const container = el('scene');
const renderer = new THREE.WebGLRenderer({antialias:true, powerPreference:'high-performance'});
renderer.setPixelRatio(Math.min(devicePixelRatio,2));
renderer.setSize(innerWidth, innerHeight);
renderer.shadowMap.enabled = true;
renderer.shadowMap.type = THREE.PCFSoftShadowMap;
renderer.toneMapping = THREE.ACESFilmicToneMapping;
renderer.toneMappingExposure = 1.12;
container.appendChild(renderer.domElement);

const scene = new THREE.Scene();
scene.fog = new THREE.Fog(0xbfd9ee, 350, 2600);
const camera = new THREE.PerspectiveCamera(72, innerWidth/innerHeight, 0.1, 9000);
camera.position.set(30,10,40);

const pmrem = new THREE.PMREMGenerator(renderer);
scene.environment = pmrem.fromScene(new RoomEnvironment(), 0.04).texture;

const hemi = new THREE.HemisphereLight(0xbdd8ff, 0x33402a, 0.75);
scene.add(hemi);
const sun = new THREE.DirectionalLight(0xfff2dd, 3.0);
sun.castShadow = true;
sun.shadow.mapSize.set(2048,2048);
sun.shadow.camera.left=-80; sun.shadow.camera.right=80; sun.shadow.camera.top=80; sun.shadow.camera.bottom=-80;
sun.shadow.camera.near=5; sun.shadow.camera.far=400;
sun.shadow.bias=-0.0004; sun.shadow.normalBias=0.03;
scene.add(sun); scene.add(sun.target);
const sunDir = new THREE.Vector3(0.55, 0.85, 0.35).normalize();

// céu em gradiente (domo)
const skyUniforms = { topColor:{value:new THREE.Color(0x2f6fd0)}, botColor:{value:new THREE.Color(0xcfe6f7)} };
const sky = new THREE.Mesh(new THREE.SphereGeometry(6000,24,14), new THREE.ShaderMaterial({
  uniforms:skyUniforms, side:THREE.BackSide, depthWrite:false, fog:false,
  vertexShader:`varying vec3 vP; void main(){ vP=position; gl_Position=projectionMatrix*modelViewMatrix*vec4(position,1.0); }`,
  fragmentShader:`uniform vec3 topColor; uniform vec3 botColor; varying vec3 vP;
    void main(){ float h=pow(max(normalize(vP).y,0.0),0.55); gl_FragColor=vec4(mix(botColor,topColor,h),1.0); }`
}));
scene.add(sky);

let worldGroup = null;      // pista + veículos (reconstruído a cada setup)
let track = null;           // {samples, length, cornerFractions, halfWidth...}
let idealLineMesh = null;
let player = null;          // veículo do jogador (estado completo)
let opponents = [];         // IA
let pausedFrom = 'racing';

// ---------------- entrada ----------------
const keys = {up:false,down:false,left:false,right:false,hand:false,drs:false};
const touch = {gas:false,brake:false,left:false,right:false,drs:false};
addEventListener('keydown', e=>{
  if(['ArrowUp','ArrowDown','ArrowLeft','ArrowRight','Space'].includes(e.code)) e.preventDefault();
  switch(e.code){
    case 'KeyW': case 'ArrowUp': keys.up=true; break;
    case 'KeyS': case 'ArrowDown': keys.down=true; break;
    case 'KeyA': case 'ArrowLeft': keys.left=true; break;
    case 'KeyD': case 'ArrowRight': keys.right=true; break;
    case 'Space': keys.hand=true; break;
    case 'KeyE': keys.drs=true; break;
    case 'KeyC': if(state==='racing'||state==='countdown') cycleCamera(); break;
    case 'KeyR': if(state==='racing') resetToTrack(); break;
    case 'KeyP': case 'Escape': togglePause(); break;
  }
});
addEventListener('keyup', e=>{
  switch(e.code){
    case 'KeyW': case 'ArrowUp': keys.up=false; break;
    case 'KeyS': case 'ArrowDown': keys.down=false; break;
    case 'KeyA': case 'ArrowLeft': keys.left=false; break;
    case 'KeyD': case 'ArrowRight': keys.right=false; break;
    case 'Space': keys.hand=false; break;
    case 'KeyE': keys.drs=false; break;
  }
});
addEventListener('blur', ()=>{ Object.keys(keys).forEach(k=>keys[k]=false); Object.keys(touch).forEach(k=>touch[k]=false); });
document.querySelectorAll('#touchControls button').forEach(btn=>{
  const k=btn.dataset.k;
  const on=e=>{e.preventDefault(); touch[k]=true;};
  const off=e=>{e.preventDefault(); touch[k]=false;};
  btn.addEventListener('pointerdown',on); btn.addEventListener('pointerup',off);
  btn.addEventListener('pointerleave',off); btn.addEventListener('pointercancel',off);
});

// ---------------- áudio do motor ----------------
let audio=null;
function initAudio(){
  if(audio){ audio.ctx.resume(); return; }
  try{
    const ctx=new (window.AudioContext||window.webkitAudioContext)();
    const master=ctx.createGain(); master.gain.value=0.0; master.connect(ctx.destination);
    const osc1=ctx.createOscillator(); osc1.type='sawtooth';
    const osc2=ctx.createOscillator(); osc2.type='square';
    const filt=ctx.createBiquadFilter(); filt.type='lowpass'; filt.frequency.value=900; filt.Q.value=2;
    const g1=ctx.createGain(); g1.gain.value=0.5; const g2=ctx.createGain(); g2.gain.value=0.25;
    osc1.connect(g1).connect(filt); osc2.connect(g2).connect(filt);
    filt.connect(master); osc1.start(); osc2.start();
    // ruído (vento/pneus)
    const len=ctx.sampleRate*1.5, buf=ctx.createBuffer(1,len,ctx.sampleRate), d=buf.getChannelData(0);
    for(let i=0;i<len;i++) d[i]=Math.random()*2-1;
    const noise=ctx.createBufferSource(); noise.buffer=buf; noise.loop=true;
    const nf=ctx.createBiquadFilter(); nf.type='bandpass'; nf.frequency.value=800; nf.Q.value=0.6;
    const ng=ctx.createGain(); ng.gain.value=0;
    noise.connect(nf).connect(ng).connect(master); noise.start();
    audio={ctx,master,osc1,osc2,filt,nf,ng};
  }catch(err){ audio=null; }
}
function updateAudio(rpmFrac, throttle, speedMs){
  if(!audio) return;
  const t=audio.ctx.currentTime, spec=player?player.spec:null;
  const base=spec?spec.engineSound:120;
  const f=base*(0.45+rpmFrac*1.9);
  audio.osc1.frequency.setTargetAtTime(f,t,0.03);
  audio.osc2.frequency.setTargetAtTime(f*0.5+3,t,0.03);
  audio.filt.frequency.setTargetAtTime(500+rpmFrac*2600+throttle*900,t,0.06);
  const running = (state==='racing'||state==='countdown');
  audio.master.gain.setTargetAtTime(running? 0.10+throttle*0.10 : 0.0, t, 0.1);
  audio.ng.gain.setTargetAtTime(clamp(Math.abs(speedMs)/90,0,1)*0.12, t, 0.1);
  audio.nf.frequency.setTargetAtTime(600+Math.abs(speedMs)*8,t,0.1);
}

// ---------------- veículos ----------------
function normalizeModObject(obj, spec){
  const wrap=new THREE.Group();
  const box=new THREE.Box3().setFromObject(obj);
  const size=box.getSize(new THREE.Vector3());
  const center=box.getCenter(new THREE.Vector3());
  // alinha o maior eixo horizontal ao eixo Z (comprimento)
  const rotY = (size.x>size.z)? Math.PI/2 : 0;
  const inner=new THREE.Group();
  obj.position.set(-center.x,-box.min.y,-center.z);
  inner.add(obj); inner.rotation.y=rotY;
  const box2=new THREE.Box3().setFromObject(inner);
  const size2=box2.getSize(new THREE.Vector3());
  const sLen=spec.length/Math.max(0.001,size2.z);
  const sWid=spec.width/Math.max(0.001,size2.x);
  const sHei=spec.height/Math.max(0.001,size2.y);
  inner.scale.set(sWid,sHei,sLen);
  const box3=new THREE.Box3().setFromObject(inner);
  const c3=box3.getCenter(new THREE.Vector3());
  inner.position.set(-c3.x, -box3.min.y, -c3.z);
  inner.traverse(m=>{ if(m.isMesh){ m.castShadow=true; m.receiveShadow=true; }});
  wrap.add(inner);
  wrap.userData={wheels:{}, rearFlap:null, isMod:true};
  return wrap;
}
function buildVehicle(spec, visualOverride=null){
  const vehicle=new THREE.Group();
  const tilt=new THREE.Group();
  vehicle.add(tilt);
  let model, wheels={}, rearFlap=null, rainMat=null, paintMat=null;
  if(visualOverride){
    model=visualOverride;
    model.userData=model.userData||{};
  } else {
    model=buildCar(spec);
    wheels=model.userData.wheels||{};
    rearFlap=model.userData.rearFlap||null;
    rainMat=model.userData.rainMat||model.userData.rainMat;
    paintMat=model.userData.paintMat||null;
    if(model.userData.rainMat===undefined && model.getObjectByName) {}
  }
  tilt.add(model);
  const beam=new BeamNGModel(bodyNodesFor(spec), model);
  beam.setVisible(settings.beam);
  const cfd=new CFDParticles(model, spec, settings.quality==='low'?450:900);
  cfd.group.visible = settings.cfd;
  const v={spec, vehicle, tilt, model, wheels, rearFlap, beam, cfd,
           pos:new THREE.Vector3(), yaw:0, vel:new THREE.Vector3(),
           u:0, vlat:0, r:0, steer:0, rpmFrac:0, gear:1, drsOn:false,
           nearestIdx:0, lateral:0, along:0, totalDist:0, prevArcCont:0,
           axPrev:0, latPrev:0, bodyRoll:0, bodyPitch:0, slipF:0, slipR:0,
           temps:[85,85,85,85], wear:0, impactCooldown:0, flapBase:null};
  if(rearFlap) v.flapBase=rearFlap.rotation.x;
  // rain light da F1 (material guardado no grupo do modelo)
  v.rainMat = model.userData.rainMat || null;
  if(!v.rainMat){
    model.traverse(m=>{ if(m.isMesh && m.material && m.material.emissiveIntensity===2) v.rainMat=m.material; });
  }
  return v;
}
function yawFromForward(tan){ return Math.atan2(-tan.x,-tan.z); }
function forwardOf(yaw){ return new THREE.Vector3(-Math.sin(yaw),0,-Math.cos(yaw)); }
function leftOf(yaw){ const f=forwardOf(yaw); return new THREE.Vector3(f.z,0,-f.x); }

// perfil de velocidade da IA por sample (curvatura -> freada)
function buildSpeedProfile(spec){
  const N=track.samples.length, L=track.length, ds=L/N;
  const top=spec.topSpeed/3.6;
  const aLatMax = (spec.cat==='F1'?30: spec.cat==='INDY'?24: spec.cat==='GT'?20:16) * (spec.brake/5.2||1);
  const prof=new Float32Array(N);
  for(let i=0;i<N;i++){
    const kappa=Math.abs(track.samples[i].curv)/Math.max(1,ds);
    prof[i]=clamp(Math.sqrt(aLatMax/Math.max(kappa,1e-5)), 11, top);
  }
  // suaviza para frente (listening: mantém o mínimo à frente)
  for(let pass=0;pass<2;pass++){
    for(let i=N-1;i>=0;i--){
      const prev=prof[(i+1)%N];
      const allowed=Math.sqrt(prev*prev + 2*(spec.brake*9.81*0.55)*ds*14);
      if(prof[i]>allowed) prof[i]=allowed;
    }
    for(let i=0;i<N;i++){
      const next=prof[(i+1)%N];
      const allowed=Math.sqrt(next*next + 2*(spec.brake*9.81*0.55)*ds*14);
      if(prof[i]>allowed) prof[i]=allowed;
    }
  }
  return prof;
}

function placeVehicleOnTrack(v, distMeters, lateral){
  const s=sampleAtArc(track, distMeters);
  const p=s.p.clone().addScaledVector(s.left, lateral);
  v.pos.set(p.x, s.p.y, p.z);
  v.yaw=yawFromForward(s.tan);
  v.vehicle.position.copy(v.pos);
  v.vehicle.rotation.set(0,v.yaw,0);
  return s;
}

function setupRace(){
  // limpa mundo anterior
  if(worldGroup){
    scene.remove(worldGroup);
    worldGroup.traverse(o=>{
      if(o.geometry) o.geometry.dispose();
      if(o.material){ (Array.isArray(o.material)?o.material:[o.material]).forEach(m=>{ if(m.map && m.map.isCanvasTexture) m.map.dispose(); m.dispose(); }); }
    });
  }
  worldGroup=new THREE.Group(); scene.add(worldGroup);
  const spec = selectedCat==='MOD' && modSpec ? modSpec : selectedCar;
  track = buildTrack(selectedTrack);
  worldGroup.add(track.group);

  // linha ideal (assistência visual)
  {
    const pos=[], idx=[];
    const N=track.samples.length;
    let vi=0;
    for(let i=0;i<N;i+=2){
      const s=track.samples[i];
      const c=s.p.clone().addScaledVector(s.left, s.raceOffset);
      const l=c.clone().addScaledVector(s.left,-0.16), r=c.clone().addScaledVector(s.left,0.16);
      pos.push(l.x,s.p.y+0.07,l.z, r.x,s.p.y+0.07,r.z);
      if(vi>0){ const a=(vi-1)*2; idx.push(a,a+2,a+1, a+1,a+2,a+3); }
      vi++;
    }
    const g=new THREE.BufferGeometry();
    g.setAttribute('position', new THREE.Float32BufferAttribute(pos,3));
    g.setIndex(idx);
    idealLineMesh=new THREE.Mesh(g, new THREE.MeshBasicMaterial({color:0x00e5ff, transparent:true, opacity:0.30, depthWrite:false}));
    idealLineMesh.visible=settings.idealLine;
    worldGroup.add(idealLineMesh);
  }
  // montanhas distantes + nuvens (posições fixas ao redor do circuito, à mão)
  {
    const cx=(track.bounds.minX+track.bounds.maxX)/2, cz=(track.bounds.minZ+track.bounds.maxZ)/2;
    const rw=(track.bounds.maxX-track.bounds.minX), rd=(track.bounds.maxZ-track.bounds.minZ);
    const R=Math.max(rw,rd)*0.85+350;
    const hillMat=new THREE.MeshStandardMaterial({color:0x4a5d4f, roughness:1});
    const hillDefs=[[0.2,150],[1.1,90],[2.2,180],[3.0,120],[4.1,160],[5.0,95],[5.9,140]];
    hillDefs.forEach(([ang,h])=>{
      const cone=new THREE.Mesh(new THREE.ConeGeometry(h*1.5,h,7), hillMat);
      cone.position.set(cx+Math.cos(ang)*R, h*0.28, cz+Math.sin(ang)*R*0.8);
      worldGroup.add(cone);
    });
    const cloudMat=new THREE.MeshBasicMaterial({color:0xffffff, transparent:true, opacity:0.55});
    for(let i=0;i<10;i++){
      const cl=new THREE.Mesh(new THREE.SphereGeometry(40+i*7,10,7), cloudMat);
      cl.scale.y=0.22;
      cl.position.set(cx+Math.cos(i*2.4)*R*0.7, 190+((i*53)%90), cz+Math.sin(i*2.4)*R*0.6);
      worldGroup.add(cl);
    }
  }

  // jogador
  player = buildVehicle(spec, (selectedCat==='MOD'&&modRoot)? normalizeModObject(modRoot.clone(true), spec) : null);
  worldGroup.add(player.vehicle);
  const startS=placeVehicleOnTrack(player, -42, -track.halfWidth*0.22);
  player.vel.copy(forwardOf(player.yaw)).multiplyScalar(0);
  player.totalDist=-42;
  { const nn=findNearest(track.samples, player.pos, 0, track.samples.length); player.nearestIdx=nn.idx; player.prevArcCont=nn.sample.arc+nn.along; }

  // oponentes (mesma categoria; MOD usa a categoria do modelo base)
  opponents=[];
  const pool=CARS.filter(c=>c.cat===spec.cat && c!==spec);
  const gridCount=7;
  for(let i=0;i<gridCount;i++){
    const ospec=pool.length? pool[i%pool.length] : spec;
    const ai=buildVehicle(ospec);
    const row=Math.floor(i/2), lane=(i%2===0)? -track.halfWidth*0.24 : track.halfWidth*0.24;
    const dist=-14 - row*13 - (i%2)*4;
    placeVehicleOnTrack(ai, dist, lane);
    ai.totalDist=dist;
    ai.speed=0; ai.skill=0.90+((i*37)%10)*0.012; ai.lat=lane;
    ai.speedProfile=buildSpeedProfile({...ospec, brake:ospec.brake*ai.skill});
    ai.name=ospec.team.split(' ')[0]+' '+(ospec.number||'');
    const nn=findNearest(track.samples, ai.pos, 0, track.samples.length);
    ai.nearestIdx=nn.idx;
    worldGroup.add(ai.vehicle);
    opponents.push(ai);
  }
  // tempos
  race_reset_times();
  gearThresholds(spec);
  updateMinimapTrack();
  applyGraphics();
}

// ---------------- marchas ----------------
function gearThresholds(spec){
  const top=spec.topSpeed/3.6, arr=[];
  for(let i=0;i<spec.gears;i++){
    const f = i===spec.gears-1? 1 : 0.30+0.70*Math.pow(i/(spec.gears-1),1.25);
    arr.push(top*f);
  }
  player.gearTops=arr;
  player.redline = spec.cat==='F1'?13500: spec.cat==='INDY'?12000: spec.cat==='GT'?8600:7600;
  player.idle = spec.cat==='F1'?4200:3500;
}
function currentGear(speed, spec){
  if(speed<-0.5) return 0; // R
  if(speed<0.4) return 1;
  const tops=player.gearTops;
  let g=1;
  for(let i=0;i<tops.length;i++){ if(speed>tops[i]) g=i+2; }
  return Math.min(spec.gears, Math.max(1,g));
}

// ---------------- tempos / corrida ----------------
let raceTime=0, lapStartT=0, lastLap=null, bestLap=null, finished=false;
function race_reset_times(){ raceTime=0; lapStartT=0; lastLap=null; bestLap=null; finished=false; }
function fmtTime(t){
  if(t==null||!isFinite(t)) return '--:--.---';
  const m=Math.floor(t/60), s=t-m*60;
  return `${m}:${s.toFixed(3).padStart(6,'0')}`;
}

// ---------------- física do jogador (estilo Assetto Corsa) ----------------
function tireForce(alpha, Fz, mu){
  const stiff=Fz*17; // rigidez lateral N/rad ~ 17 × carga
  const cap=mu*Fz;
  const lin=-stiff*alpha;
  return cap*Math.tanh(lin/Math.max(1,cap));
}
function updateTrackRelation(v, window=40){
  const nn=findNearest(track.samples, v.pos, v.nearestIdx, window);
  v.nearestIdx=nn.idx; v.lateral=nn.lateral; v.along=nn.along;
  v.sample=nn.sample;
  return nn;
}
function physicsStep(dt, input){
  const spec=player.spec, m=spec.weight;
  const F=forwardOf(player.yaw), L=leftOf(player.yaw);
  let u=player.vel.dot(F), v=player.vel.dot(L);
  const r=player.r;

  // relação com a pista (superfície, zebras, grama, muro)
  const nn=updateTrackRelation(player, 34);
  const latAbs=Math.abs(player.lateral);
  const half=track.halfWidth;
  const compound=TIRE_COMPOUNDS[settings.tire];
  let surfaceMu=1, surfaceDrag=0, onKerb=false, onGrass=false;
  if(latAbs<=half){ surfaceMu=1; }
  else if(latAbs<=half+1.15){ surfaceMu=0.92; onKerb=true; }
  else { surfaceMu=0.48; surfaceDrag=0.55; onGrass=true; }
  const muBase=compound.mu*surfaceMu*(spec.cat==='RUA'?0.92:1.0);

  // --- aerodinâmica / CFD (mapa OpenFOAM + esteira + dano) ---
  const wake=wakeFactorFor(player.totalDist, player.totalDist);
  const aero=computeAero(spec, u, {drs:player.drsOn, pushToPass: keys.drs||touch.drs, wingAdj:settings.wingAdj,
    yawRate:r, slip: v/Math.max(6,Math.abs(u)), wakeFactor:wake, damage:player.beam?player.beam.damage01():0});
  player.aeroNow=aero; player.wakeNow=wake;

  // --- cargas nos eixos (estática + transferência longitudinal + downforce) ---
  const wb=spec.wheelbase, a=wb*0.58, b=wb*0.42;
  const g=9.81;
  const cgH = spec.cat==='F1'?0.28: spec.cat==='INDY'?0.30: 0.46;
  const longTransfer = m*player.axPrev*cgH/wb;
  const Fzf=Math.max(900, m*g*(b/wb) - longTransfer + aero.downF);
  const Fzr=Math.max(900, m*g*(a/wb) + longTransfer + aero.downR);

  // --- direção (caixa com relação velocidade-dependente, estilo AC) ---
  const speedAbs=Math.abs(u);
  const maxSteer=(spec.cat==='F1'?0.52:0.62)/(1+speedAbs/55);
  const steerTarget=input.steer*maxSteer;
  const steerRate=4.5;
  player.steer += clamp(steerTarget-player.steer, -steerRate*dt, steerRate*dt);
  const steerEff=player.steer*(u<-0.5?-1:1);

  // --- marchas / rpm ---
  player.gear=currentGear(u, spec);
  let rpmFrac;
  if(player.gear===0){ rpmFrac=0.35+0.4*input.brake; }
  else {
    const top=player.gearTops[player.gear-1];
    const prevTop=player.gear>1?player.gearTops[player.gear-2]:2.5;
    const lo=prevTop*0.62, hi=top;
    rpmFrac=clamp((speedAbs-lo)/Math.max(1,(hi-lo)),0,1);
    rpmFrac=0.42+0.58*rpmFrac;
    if(state==='countdown') rpmFrac=Math.max(rpmFrac, 0.3+0.5*input.throttle);
  }
  player.rpmFrac=lerp(player.rpmFrac||0, rpmFrac, 1-Math.exp(-dt*14));

  // --- forças longitudinais pedidas ---
  let throttle=input.throttle;
  if(state==='countdown'){ throttle=0; }
  const pushBoost = (spec.pushToPass && (keys.drs||touch.drs))? 1.16 : 1.0;
  const gearFactor = player.gear>0? lerp(1.30, 0.80, (player.gear-1)/Math.max(1,spec.gears-1)) : 0.7;
  const powerW=spec.power*745*0.84;
  let engineForce=0;
  if(player.gear>0){
    engineForce = throttle*powerW*gearFactor*pushBoost/Math.max(4,speedAbs);
    // híbrido F1: reforço elétrico em velocidade média/alta
    if(spec.hybrid && throttle>0.5 && speedAbs>25) engineForce*=1.10;
    // corte por TC (resistência) — estimado aqui, limitado pelo círculo abaixo
    engineForce*= (1 - Math.pow(clamp(speedAbs/(spec.topSpeed/3.6),0,1),6)*0.18);
  }
  let brakeForce=0;
  const reversing = input.brake>0 && u<0.6;
  if(input.brake>0 && !reversing && state==='racing'){
    const brakeG=spec.brake*g*(0.42+0.58*Math.min(1,speedAbs/65));
    brakeForce=input.brake*m*brakeG;
  }
  if(input.hand){
    brakeForce += m*g*0.55*(u>=0?1:-1)*Math.sign(Math.max(0.001,speedAbs))* (u>=0?1:1);
    brakeForce = Math.abs(brakeForce);
  }
  // distribuição drive/brake por eixo
  const driveFrontShare = spec.driven==='AWD'?0.42:0;
  const brakeFrontShare=settings.brakeBias;
  let FxF = engineForce*driveFrontShare - brakeForce*brakeFrontShare*(u>=0?1:-1)*(input.hand?0:1);
  let FxR = engineForce*(1-driveFrontShare) - brakeForce*(1-brakeFrontShare)*(u>=0?1:-1);
  if(input.hand){ FxR -= Math.sign(u||1)*m*g*0.4; FxF*=-0.1; }
  if(reversing && state==='racing'){
    const revF=input.brake*m*g*0.32;
    FxF=-revF*driveFrontShare; FxR=-revF*(1-driveFrontShare);
  }
  if(throttle<0.03 && !reversing && speedAbs>1){
    // freio-motor
    FxR -= Math.sign(u)*m*0.8;
  }

  // --- forças laterais Pacejka por eixo ---
  const denom=Math.max(2.5,speedAbs);
  const alphaF=Math.atan2(v+a*r, denom)-steerEff;
  const alphaR=Math.atan2(v-b*r, denom);
  player.slipF=alphaF; player.slipR=alphaR;
  let Fyf=tireForce(alphaF, Fzf, muBase);
  let Fyr=tireForce(alphaR, Fzr, muBase*(spec.cat==='RUA'?0.94:1.0));
  if(input.hand) Fyr*=0.18;

  // --- círculo de tração / aderência + TC/ABS ---
  const capF=muBase*Fzf, capR=muBase*Fzr;
  // TC: limita a força motora traseira ao que sobra no círculo
  if(settings.tc && FxR>0){
    const remain=Math.sqrt(Math.max(0,capR*capR-Fyr*Fyr));
    if(FxR>remain) FxR=remain;
  }
  if(settings.abs && brakeForce>0){
    const remF=Math.sqrt(Math.max(0,capF*capF-Fyf*Fyf));
    const demandF=Math.abs(FxF);
    if(demandF>remF){ const f=0.72+0.20*Math.sin(raceTime*36); FxF*=f*(remF/Math.max(1,demandF)); }
    const remR=Math.sqrt(Math.max(0,capR*capR-Fyr*Fyr));
    const demandR=Math.abs(FxR);
    if(demandR>remR){ const f=0.72+0.20*Math.sin(raceTime*36+1.7); FxR*=f*(remR/Math.max(1,demandR)); }
  }
  // limita cada eixo ao círculo
  const circ=(Fx,Fy,cap)=>{
    const mag=Math.hypot(Fx,Fy);
    if(mag>cap && mag>0){ const s=cap/mag; return [Fx*s,Fy*s]; }
    return [Fx,Fy];
  };
  [FxF,Fyf]=circ(FxF,Fyf,capF);
  [FxR,Fyr]=circ(FxR,Fyr,capR);

  // --- arrasto / resistência / grama ---
  const dragForce=aero.dragN*Math.sign(u);
  const rollForce=Math.sign(u)*m*g*0.012*(onGrass?4:1);
  const grassForce=onGrass? -Math.sign(u)*m*surfaceDrag*3.2 : 0;
  const Fx=FxF+FxR-dragForce-rollForce+grassForce;
  const Fy=Fyf+Fyr;

  // --- integra (referencial girante) ---
  const Iz=m*wb*wb*0.115;
  const uDot=Fx/m + v*r;
  const vDot=Fy/m - u*r;
  const rDot=(a*Fyf - b*Fyr)/Iz;
  let u2=u+uDot*dt, v2=v+vDot*dt, r2=clamp(r+rDot*dt,-2.6,2.6);
  if(speedAbs<0.35 && input.throttle<0.03 && !reversing){ u2*=0.6; v2*=0.6; r2*=0.5; }
  player.u=u2; player.vlat=v2; player.r=r2;
  player.axPrev=lerp(player.axPrev, uDot, 1-Math.exp(-dt*8));
  player.latPrev=lerp(player.latPrev, vDot, 1-Math.exp(-dt*8));
  player.yaw += r2*dt;
  const Fn=forwardOf(player.yaw), Ln=leftOf(player.yaw);
  player.vel.copy(Fn).multiplyScalar(u2).addScaledVector(Ln,v2);
  player.pos.addScaledVector(player.vel, dt);

  // --- muro: colisão (BeamNG) ---
  handleBarrierCollision(dt, onGrass);
  // --- IA: colisão ---
  handleAICollision(dt);

  // temperaturas de pneu (carga × deslizamento)
  const lockF = settings.abs? 0: (Math.abs(FxF)/Math.max(1,capF));
  const heat=[Math.abs(alphaF)*26+Math.abs(FxF)/m*1.1, Math.abs(alphaF)*26+Math.abs(FxF)/m*1.1,
              Math.abs(alphaR)*24+Math.abs(FxR)/m*1.3+(input.hand?9:0),
              Math.abs(alphaR)*24+Math.abs(FxR)/m*1.3+(input.hand?9:0)];
  for(let i=0;i<4;i++){
    const target=compound.temp-12+heat[i]*3.2+(onGrass?-25:0);
    player.temps[i]=lerp(player.temps[i], clamp(target,20,150), 1-Math.exp(-dt*0.8));
  }
  player.wear=Math.min(1,(player.wear||0)+dt*(0.0016*compound.wear)*(0.5+Math.abs(alphaR)*6));
  player.onKerb=onKerb; player.onGrass=onGrass; player.muNow=muBase;
  player.inputNow=input;
}

// distância ao rival à frente -> fator de "ar limpo" para downforce
function wakeFactorFor(myTotal, _unused){
  let f=1;
  for(const ai of opponents){
    const gap=ai.totalDist-myTotal;
    if(gap>0 && gap<38){
      const latDiff=Math.abs((ai.lat||0)-(player?player.lateral:0));
      if(latDiff<5){
        const w=clamp(1-(gap/38)*0.5, 0.42, 1) * (latDiff<2? 0.75: 1);
        f=Math.min(f, Math.max(0.45,w));
      }
    }
  }
  return f;
}

function handleBarrierCollision(dt, onGrass){
  const half=track.halfWidth, wallDist=half+2.35;
  const lat=player.lateral;
  if(Math.abs(lat)>wallDist){
    const s=player.sample; if(!s) return;
    const sign=Math.sign(lat);
    // recoloca no limite
    const target=sign*wallDist;
    const corr=player.pos.clone().sub(s.p);
    const newLat=target;
    const alongC=corr.dot(s.tan);
    const np=s.p.clone().addScaledVector(s.left,newLat).addScaledVector(s.tan,alongC);
    np.y=player.pos.y;
    player.pos.copy(np);
    // velocidade normal (para fora)
    const nOut=s.left.clone().multiplyScalar(sign);
    const vn=player.vel.dot(nOut);
    if(vn>0){
      player.vel.addScaledVector(nOut, -vn*1.30); // restituição + perda tangencial
      player.vel.multiplyScalar(0.86);
    }
    player.impactCooldown-=dt;
    if(player.impactCooldown<=0 && vn>1.2){
      player.impactCooldown=0.25;
      // ponto e direção no espaço local do carro (BeamNG)
      const localP=worldToCarLocal(player.pos.clone().addScaledVector(s.tan, 0.5));
      const inwardWorld=nOut.clone().multiplyScalar(-1);
      const localDir=worldDirToCarLocal(inwardWorld);
      const strength=clamp((vn-1.0)/11, 0.08, 1);
      player.beam.applyImpact(localP, localDir, strength, 1.5);
      thud(strength);
      if(strength>0.45) showMsg('COLIDÃO!', 700);
    }
    player.r*=0.55;
  }
}
function worldToCarLocal(p){
  const rel=p.clone().sub(player.pos);
  const F=forwardOf(player.yaw), L=leftOf(player.yaw);
  return new THREE.Vector3(rel.dot(L), 0.5, -rel.dot(F)); // z local: - = frente
}
function worldDirToCarLocal(d){
  const F=forwardOf(player.yaw), L=leftOf(player.yaw);
  return new THREE.Vector3(d.dot(L), 0.15, -d.dot(F)).normalize();
}
function handleAICollision(dt){
  player.impactCooldown-=dt;
  for(const ai of opponents){
    const rel=ai.pos.clone().sub(player.pos);
    const F=forwardOf(player.yaw), L=leftOf(player.yaw);
    const along=rel.dot(F), lat=rel.dot(L);
    const halfLen=(player.spec.length+ai.spec.length)/2*0.92;
    const halfWid=(player.spec.width+ai.spec.width)/2*0.92;
    if(Math.abs(along)<halfLen && Math.abs(lat)<halfWid){
      const dirAway=rel.clone().multiplyScalar(-1).setY(0);
      if(dirAway.lengthSq()<0.001) dirAway.copy(F).multiplyScalar(-1);
      dirAway.normalize();
      const push=(halfLen-Math.abs(along))+0.15;
      player.pos.addScaledVector(dirAway,push*0.7);
      const aiVel=ai.tanNow? ai.tanNow.clone().multiplyScalar(ai.speed||0): new THREE.Vector3();
      const closing=player.vel.clone().sub(aiVel).dot(dirAway.clone().multiplyScalar(-1));
      player.vel.addScaledVector(dirAway, Math.max(1.5, closing*0.75));
      player.vel.multiplyScalar(0.92);
      ai.speed=Math.max(0,(ai.speed||0)*0.55);
      if(player.impactCooldown<=0){
        player.impactCooldown=0.35;
        const localP=worldToCarLocal(ai.pos);
        const localDir=worldDirToCarLocal(dirAway.clone().multiplyScalar(-1));
        player.beam.applyImpact(localP, localDir, clamp(Math.abs(closing)/13+0.25,0.15,1), 1.4);
        thud(0.7); showMsg('TOQUE!', 600);
      }
    }
  }
}

// ---------------- IA ----------------
function updateAI(dt){
  for(const ai of opponents){
    const spec=ai.spec;
    const aheadIdx=Math.floor(((ai.totalDist%(track.length))+track.length)%track.length/track.length*track.samples.length);
    const prof=ai.speedProfile;
    const lookIdx=(aheadIdx+Math.floor((ai.speed*0.9)/Math.max(1,track.length/track.samples.length)))%track.samples.length;
    let target=prof[lookIdx]*ai.skill;
    // ultrapassagem/evitar: se jogador logo à frente, desvia
    let latTarget=0;
    const sHere=sampleAtArc(track, ai.totalDist);
    latTarget=sHere.raceOffset*0.72;
    const gapP=player.totalDist-ai.totalDist;
    if(gapP>0 && gapP<22){
      const side = (player.lateral>latTarget)? -1:1;
      latTarget=clamp(latTarget + side*track.halfWidth*0.42, -track.halfWidth*0.62, track.halfWidth*0.62);
      if(Math.abs(player.lateral-latTarget)<2.2) target=ai.speed*0.96;
    }
    // rival à frente
    for(const o of opponents){
      if(o===ai) continue;
      const g=o.totalDist-ai.totalDist;
      if(g>0&&g<16&&Math.abs((o.lat||0)-latTarget)<2.4){
        latTarget=clamp(latTarget+(o.lat>latTarget?-2.4:2.4), -track.halfWidth*0.62, track.halfWidth*0.62);
        target=Math.min(target, o.speed*1.02);
      }
    }
    const top=spec.topSpeed/3.6;
    const accel=clamp(spec.power*0.011,7,13)*(1-ai.speed/top*0.55);
    if(ai.speed<target) ai.speed=Math.min(target, ai.speed+accel*dt);
    else ai.speed=Math.max(target, ai.speed-spec.brake*9.81*0.75*dt);
    ai.lat=lerp(ai.lat||0, latTarget, 1-Math.exp(-dt*1.6));
    ai.totalDist+=ai.speed*dt;
    const s=sampleAtArc(track, ai.totalDist);
    const p=s.p.clone().addScaledVector(s.left, ai.lat);
    ai.pos.set(p.x, s.p.y, p.z);
    ai.tanNow=s.tan.clone();
    ai.vehicle.position.copy(ai.pos);
    ai.vehicle.rotation.set(0, yawFromForward(s.tan), 0);
    ai.nearestIdx=s.idx;
    // rodas
    const w=ai.wheels;
    if(w){
      const spin=(ai.speed/Math.max(0.2, ai.model.userData.radius||0.35))*dt;
      ['FL','FR','RL','RR'].forEach(k=>{ if(w[k]) w[k].spin.rotation.x-=spin; });
    }
    if(ai.rearFlap && ai.flapBase!=null){
      const onStraight = s.tan && Math.abs(track.samples[(s.idx+8)%track.samples.length].curv)<0.004;
      ai.rearFlap.rotation.x=lerp(ai.rearFlap.rotation.x, onStraight&&spec.drs? ai.flapBase*0.3: ai.flapBase, 1-Math.exp(-dt*5));
    }
  }
}

// ---------------- reset / câmera / mensagens ----------------
function resetToTrack(){
  if(!player||!track) return;
  const nn=updateTrackRelation(player, 60);
  const s=nn.sample;
  const lat=clamp(s.raceOffset*0.8, -track.halfWidth*0.5, track.halfWidth*0.5);
  const p=s.p.clone().addScaledVector(s.left, lat);
  player.pos.set(p.x,s.p.y,p.z);
  player.yaw=yawFromForward(s.tan);
  const u=Math.max(6, Math.abs(player.u||0)*0.4);
  player.vel.copy(s.tan).multiplyScalar(u);
  player.r=0; player.vlat=0;
  const cont=s.arc+0;
  player.totalDist += wrappedDelta(cont, player.prevArcCont, track.length);
  player.prevArcCont=cont;
  player.vehicle.position.copy(player.pos);
  showMsg('DE VOLTA À PISTA', 900);
}
function wrappedDelta(a,b,L){
  let d=a-b;
  while(d>L/2) d-=L; while(d<-L/2) d+=L;
  return d;
}
let camMode=0; // 0 chase, 1 hood, 2 cockpit
const CAM_NAMES=['CÂMERA DE PERSEGUIÇÃO','CAPÔ','COCKPIT'];
function cycleCamera(){ camMode=(camMode+1)%3; showMsg(CAM_NAMES[camMode], 800); }
let camYawSm=null;
function updateCamera(dt){
  if(state==='garage'){
    const t=performance.now()*0.00012;
    const c=player.vehicle.position;
    const r=player.spec.length*2.1+4;
    camera.position.set(c.x+Math.cos(t)*r, c.y+player.spec.height*1.7+1.2, c.z+Math.sin(t)*r);
    camera.lookAt(c.x, c.y+player.spec.height*0.55, c.z);
    return;
  }
  const pos=player.pos, spec=player.spec;
  if(camMode===0){
    if(camYawSm==null) camYawSm=player.yaw;
    let d=player.yaw-camYawSm;
    while(d>Math.PI)d-=Math.PI*2; while(d<-Math.PI)d+=Math.PI*2;
    camYawSm += d*(1-Math.exp(-dt*3.2)) + (player.r||0)*dt*0.4;
    const back=forwardOf(camYawSm);
    const dist=spec.length*1.45+3.2+clamp(Math.abs(player.u||0)*0.012,0,1.6);
    const h=spec.height*1.55+0.9;
    const target=pos.clone().addScaledVector(back,-dist); target.y=pos.y+h;
    camera.position.lerp(target, 1-Math.exp(-dt*7));
    const look=pos.clone().addScaledVector(forwardOf(player.yaw), spec.length*0.7); look.y=pos.y+spec.height*0.7;
    camera.lookAt(look);
  } else {
    const F=forwardOf(player.yaw), L=leftOf(player.yaw);
    let local;
    if(camMode===1) local=new THREE.Vector3(0, spec.height*0.98, -spec.length*0.20);
    else local=new THREE.Vector3(0, spec.height*(spec.cat==='RUA'||spec.cat==='GT'?1.02:0.90), spec.length*0.03);
    const wp=pos.clone().addScaledVector(F,-local.z).addScaledVector(L,local.x); wp.y=pos.y+local.y;
    // trepidação de zebra/grama
    camera.position.copy(wp);
    const look=wp.clone().addScaledVector(F,14); look.y=wp.y-0.4;
    camera.lookAt(look);
    camYawSm=player.yaw;
  }
}
let msgTimer=null;
function showMsg(text, ms=1200){
  const m=el('msgCenter'); m.textContent=text; m.style.opacity=1;
  if(msgTimer) clearTimeout(msgTimer);
  msgTimer=setTimeout(()=>{ m.style.opacity=0; }, ms);
}
function thud(strength){
  if(!audio) return;
  const t=audio.ctx.currentTime;
  const o=audio.ctx.createOscillator(); o.type='sine';
  o.frequency.setValueAtTime(70,t); o.frequency.exponentialRampToValueAtTime(38,t+0.18);
  const gn=audio.ctx.createGain();
  gn.gain.setValueAtTime(0.25*strength,t); gn.gain.exponentialRampToValueAtTime(0.001,t+0.22);
  o.connect(gn).connect(audio.ctx.destination); o.start(t); o.stop(t+0.25);
}

// ---------------- HUD ----------------
let minimapPts=[];
function updateMinimapTrack(){
  minimapPts=[];
  if(!track) return;
  const b=track.bounds;
  const sx=200/Math.max(1,(b.maxX-b.minX)), sz=130/Math.max(1,(b.maxZ-b.minZ));
  const sc=Math.min(sx,sz);
  for(let i=0;i<track.samples.length;i+=Math.max(2,Math.floor(track.samples.length/240))){
    const p=track.samples[i].p;
    minimapPts.push([(p.x-b.minX)*sc+10,(p.z-b.minZ)*sc+10]);
  }
  minimapPts.sc=sc; minimapPts.b=b;
}
function drawMinimap(){
  const c=el('minimap'); if(!c||!track) return;
  const x=c.getContext('2d');
  x.clearRect(0,0,220,150);
  x.strokeStyle='rgba(0,229,255,0.85)'; x.lineWidth=2.4; x.beginPath();
  minimapPts.forEach(([px,py],i)=> i===0? x.moveTo(px,py): x.lineTo(px,py));
  x.closePath(); x.stroke();
  const sc=minimapPts.sc, b=minimapPts.b;
  const plot=(p,color,r)=>{ x.fillStyle=color; x.beginPath(); x.arc((p.x-b.minX)*sc+10,(p.z-b.minZ)*sc+10,r,0,7); x.fill(); };
  opponents.forEach(ai=>plot(ai.pos,'#ff5252',2.6));
  if(player) plot(player.pos,'#ffffff',4);
}
function rankOf(){
  let rank=1;
  for(const ai of opponents) if(ai.totalDist>player.totalDist) rank++;
  return rank;
}
function updateHUD(){
  if(!player) return;
  const spec=player.spec, u=player.u||0;
  el('speedVal').textContent=Math.round(Math.abs(u)*3.6);
  el('gearVal').textContent= player.gear===0?'R': player.gear;
  const rpm=Math.round((player.idle+(player.redline-player.idle)*(player.rpmFrac||0)));
  el('rpmVal').textContent=`${rpm} rpm`;
  el('rpmFill').style.width=`${(player.rpmFrac||0)*100}%`;
  const drsBadge=el('drsBadge');
  const drsAvailable = spec.drs || spec.pushToPass;
  drsBadge.textContent = spec.pushToPass? 'PUSH' : 'DRS';
  drsBadge.classList.toggle('on', !!(player.drsOn && drsAvailable));
  drsBadge.style.visibility = drsAvailable? 'visible':'hidden';
  el('ersBadge').classList.toggle('on', !!(spec.hybrid && (player.inputNow?.throttle||0)>0.6 && Math.abs(u)>20));
  el('hudPos').textContent='P'+rankOf();
  const L=track.length;
  const lapNum=settings.laps>=99? Math.floor(player.totalDist/L)+1 : clamp(Math.floor(player.totalDist/L)+1,1,settings.laps);
  el('hudLap').textContent=`V ${Math.max(1,lapNum)}/${settings.laps>=99?'∞':settings.laps}`;
  el('hudTime').textContent=fmtTime(raceTime-lapStartT);
  // curva atual/próxima
  if(track.cornerFractions.length){
    const frac=((player.totalDist/L)%1+1)%1;
    let txt='—', sub='setor';
    for(const c of track.cornerFractions){
      let d=c.frac-frac; if(d<0)d+=1;
      const distM=d*L;
      if(distM<170){ txt=c.name; sub=distM<25? 'agora!': `em ${Math.round(distM)} m`; break; }
    }
    el('hudCorner').textContent=txt;
    el('hudLapDelta').textContent= sub + (bestLap? ` · recorde ${fmtTime(bestLap)}`:'');
  }
  const aero=player.aeroNow;
  if(aero){
    const downKg=(aero.downF+aero.downR)/9.81;
    el('cfdDown').textContent=`${Math.round(downKg)} kg`;
    el('cfdDrag').textContent=`${Math.round(aero.dragN)} N`;
    el('cfdCd').textContent=aero.cdEff.toFixed(2);
  }
  el('cfdWakeVal').textContent=`${Math.round((player.wakeNow||1)*100)}%`;
  el('cfdWakeFill').style.width=`${(player.wakeNow||1)*100}%`;
  el('tireFL').textContent=Math.round(player.temps[0])+'°';
  el('tireFR').textContent=Math.round(player.temps[1])+'°';
  el('tireRL').textContent=Math.round(player.temps[2])+'°';
  el('tireRR').textContent=Math.round(player.temps[3])+'°';
  const dmg=player.beam?player.beam.damage01():0;
  el('dmgVal').textContent=`${Math.round(dmg*100)}%`;
  el('dmgFill').style.width=`${dmg*100}%`;
  const inp=player.inputNow||{throttle:0,brake:0,steer:0};
  el('inThrottle').style.width=`${inp.throttle*100}%`;
  el('inBrake').style.width=`${inp.brake*100}%`;
  const st=el('inSteer');
  const spct=clamp(((player.steer||0)/0.6)*50,-48,48);
  st.style.left=`${50+spct}%`; st.style.width='2%';
}

// ---------------- leitura de controles -> input ----------------
function readInput(){
  const throttle=(keys.up||touch.gas)?1:0;
  const brake=(keys.down||touch.brake)?1:0;
  let steer=0;
  if(keys.left||touch.left) steer+=1;
  if(keys.right||touch.right) steer-=1;
  return {throttle, brake, steer, hand:keys.hand};
}

// ---------------- ambiente / gráficos ----------------
function applyEnvironment(mode){
  settings.time=mode;
  if(mode==='day'){
    skyUniforms.topColor.value.set(0x2f6fd0); skyUniforms.botColor.value.set(0xcfe6f7);
    scene.fog.color.set(0xbfd9ee); scene.fog.near=350; scene.fog.far=2600;
    sun.color.set(0xfff2dd); sun.intensity=3.0; sunDir.set(0.55,0.85,0.35);
    hemi.intensity=0.75; renderer.toneMappingExposure=settings.path?1.12:1.0;
  } else if(mode==='sunset'){
    skyUniforms.topColor.value.set(0x35507e); skyUniforms.botColor.value.set(0xff9a56);
    scene.fog.color.set(0xe0a37a); scene.fog.near=250; scene.fog.far=2000;
    sun.color.set(0xffb36b); sun.intensity=2.6; sunDir.set(-0.75,0.28,0.4);
    hemi.intensity=0.45; renderer.toneMappingExposure=settings.path?1.15:1.02;
  } else {
    skyUniforms.topColor.value.set(0x050914); skyUniforms.botColor.value.set(0x14243e);
    scene.fog.color.set(0x0a1626); scene.fog.near=160; scene.fog.far=1500;
    sun.color.set(0x9db8ff); sun.intensity=0.5; sunDir.set(0.3,0.8,-0.4);
    hemi.intensity=0.18; renderer.toneMappingExposure=settings.path?1.05:0.95;
  }
  sunDir.normalize();
}
function applyGraphics(){
  const q=settings.quality;
  renderer.setPixelRatio(q==='high'? Math.min(devicePixelRatio,2): q==='mid'? Math.min(devicePixelRatio,1.5): 1);
  const sz=q==='high'?2048: q==='mid'?1024:512;
  if(sun.shadow.mapSize.x!==sz){
    sun.shadow.mapSize.set(sz,sz);
    if(sun.shadow.map){ sun.shadow.map.dispose(); sun.shadow.map=null; }
  }
  renderer.shadowMap.enabled=true;
  // "Path tracing" (visual UE5): GI/reflexos por ambiente físico + exposição
  worldGroup && worldGroup.traverse(o=>{
    if(o.isMesh && o.material){
      const mats=Array.isArray(o.material)?o.material:[o.material];
      mats.forEach(m=>{ if('envMapIntensity' in m) m.envMapIntensity=settings.path?1.15:0.45; });
    }
  });
  renderer.toneMappingExposure=settings.path?1.12:0.98;
  if(player){ player.cfd.group.visible=settings.cfd; player.beam.setVisible(settings.beam); }
  opponents.forEach(ai=>{ ai.cfd.group.visible=false; ai.beam.setVisible(settings.beam); });
  if(idealLineMesh) idealLineMesh.visible=settings.idealLine;
}

// ---------------- garagem (UI) ----------------
function specDetailsHTML(spec){
  const bar=(label,val,max)=>`<span>${label} <b>${val}</b><i><b style="width:${clamp(max*100,2,100)}%"></b></i></span>`;
  return `<b>${spec.name}</b> · ${spec.team}<br>
  ${spec.power} cv · ${spec.weight} kg · ${spec.topSpeed} km/h · ${spec.driven} · câmbio ${spec.gears} marchas<br>
  <span class="spec-bars">
    ${bar('Potência', spec.power+' cv', spec.power/1500)}
    ${bar('Vel. máxima', spec.topSpeed+' km/h', spec.topSpeed/380)}
    ${bar('100-200 aceleração', spec.accel.toFixed(1)+' s 0-100', (4-spec.accel)/4)}
    ${bar('Freio', spec.brake.toFixed(1)+' g', spec.brake/5.5)}
    ${bar('Downforce CFD', (spec.clf+spec.clr).toFixed(1)+' Cl', (spec.clf+spec.clr)/4.2)}
    ${bar('Peso- AI', spec.weight+' kg', (2100-spec.weight)/1500)}
  </span>
  <small>Perfil da carroceria desenhado à mão → malha Blender/Unreal + mapa CFDOF (Cd ${spec.cd}, Cl total ${(spec.clf+spec.clr).toFixed(2)}).</small>`;
}
function renderCars(){
  const list=el('carList'); list.innerHTML='';
  if(selectedCat==='MOD'){
    if(modSpec){
      const b=document.createElement('button'); b.className='car-card selected';
      b.innerHTML=`<span class="car-swatch" style="background:${modSpec.color};--accent:${modSpec.accent}"></span>
        <span><b>${modSpec.name}</b><span>MOD importado · ${modSpec.team}</span><em>${modSpec.power} cv (base)</em></span>`;
      list.appendChild(b);
    } else {
      list.innerHTML='<div class="car-details">Nenhum mod ainda. Arraste um <b>.glb/.gltf/.obj</b> abaixo — ele entra em “MOD” e é só pilotar.</div>';
      el('carDetails').innerHTML='Categorias reais: <b>F1</b> (10 equipes), <b>Indy</b> (Dallara DW12), <b>GT3</b> e <b>RUA</b> (supercarros).';
      return;
    }
  } else {
    CARS.filter(c=>c.cat===selectedCat).forEach(spec=>{
      const b=document.createElement('button');
      b.className='car-card'+(spec===selectedCar?' selected':'');
      b.innerHTML=`<span class="car-swatch" style="background:${spec.color};--accent:${spec.accent}"></span>
        <span><b>${spec.name}</b><span>${spec.team}</span><em>${spec.power} cv · ${spec.topSpeed} km/h</em></span>`;
      b.addEventListener('click', ()=>{
        selectedCar=spec; renderCars(); schedulePreviewRebuild();
      });
      list.appendChild(b);
    });
  }
  const spec= selectedCat==='MOD'? modSpec : selectedCar;
  if(spec) el('carDetails').innerHTML=specDetailsHTML(spec);
}
function renderTracks(){
  const list=el('trackList'); list.innerHTML='';
  TRACKS.forEach(def=>{
    const b=document.createElement('button');
    b.className='track-card'+(def===selectedTrack?' selected':'');
    b.innerHTML=`<span><b>${def.name}</b><span>${def.country} · ${(def.corners||[]).length} curvas nomeadas</span></span><span class="lap">${def.lapKm}</span>`;
    b.addEventListener('click', ()=>{ selectedTrack=def; renderTracks(); schedulePreviewRebuild(); });
    list.appendChild(b);
  });
}
let previewTimer=null;
function schedulePreviewRebuild(){
  if(previewTimer) clearTimeout(previewTimer);
  previewTimer=setTimeout(()=>{ if(state==='garage'){ el('loading').classList.remove('hidden'); setupRace(); el('loading').classList.add('hidden'); } },220);
}
async function loadModFile(file){
  if(!file) return;
  const name=file.name;
  const ext=name.split('.').pop().toLowerCase();
  const url=URL.createObjectURL(file);
  try{
    let root;
    if(ext==='obj'){
      root=await new OBJLoader().loadAsync(url);
    } else if(ext==='glb'||ext==='gltf'){
      const g=await new GLTFLoader().loadAsync(url);
      root=g.scene;
    } else { toast('Formato não suportado:use .glb, .gltf ou .obj'); return; }
    modRoot=root;
    const template=(selectedCat!=='MOD'&&selectedCar)? selectedCar : CARS[0];
    modSpec={...template, name:name.replace(/\.[^.]+$/,''), team:'MOD (importado)', color:'#00a8cc', accent:'#ffd400'};
    modFileName=name;
    el('modName').textContent='✓ '+name+' carregado — categoria MOD liberada';
    selectedCat='MOD';
    document.querySelectorAll('#catTabs button').forEach(x=>x.classList.toggle('active',x.dataset.cat==='MOD'));
    renderCars();
    schedulePreviewRebuild();
    toast('Mod carregado e ajustado: entre em MOD e IR PARA A PISTA.');
  }catch(err){
    console.error(err);
    toast('Não consegui ler o modelo 3D. Verifique se é um .glb/.gltf/.obj válido.');
  } finally { URL.revokeObjectURL(url); }
}
let toastTimer=null;
function toast(msg){
  const t=el('toast'); t.textContent=msg; t.classList.remove('hidden');
  if(toastTimer) clearTimeout(toastTimer);
  toastTimer=setTimeout(()=>t.classList.add('hidden'),3600);
}
function readSettings(){
  settings.laps=parseInt(el('selLaps').value,10);
  settings.tire=el('selTire').value;
  settings.tc=el('optTC').checked; settings.abs=el('optABS').checked; settings.idealLine=el('optPT').checked;
  settings.path=el('optPath').checked; settings.cfd=el('optCFD').checked; settings.beam=el('optBeam').checked;
  settings.quality=el('selQuality').value;
  settings.brakeBias=parseInt(el('rngBrake').value,10)/100;
  settings.wingAdj=parseInt(el('rngWing').value,10);
}
function bindGarageUI(){
  document.querySelectorAll('#catTabs button').forEach(btn=>{
    btn.addEventListener('click', ()=>{
      selectedCat=btn.dataset.cat;
      document.querySelectorAll('#catTabs button').forEach(x=>x.classList.toggle('active',x===btn));
      renderCars();
    });
  });
  el('rngBrake').addEventListener('input', e=>{ el('brakeVal').textContent=e.target.value+'%'; });
  el('rngWing').addEventListener('input', e=>{ const v=parseInt(e.target.value,10); el('wingVal').textContent=(v>0?'+':'')+v+'°'; });
  el('selTime').addEventListener('change', e=>{ readSettings(); applyEnvironment(settings.time); });
  el('optPath').addEventListener('change', ()=>{ readSettings(); applyEnvironment(settings.time); applyGraphics(); });
  el('optCFD').addEventListener('change', ()=>{ readSettings(); applyGraphics(); });
  el('optBeam').addEventListener('change', ()=>{ readSettings(); applyGraphics(); });
  el('optPT').addEventListener('change', ()=>{ readSettings(); applyGraphics(); });
  el('selQuality').addEventListener('change', ()=>{ readSettings(); applyGraphics(); });
  el('modInput').addEventListener('change', e=> loadModFile(e.target.files[0]));
  const drop=el('modDrop');
  ['dragenter','dragover'].forEach(ev=>drop.addEventListener(ev,e=>{e.preventDefault();drop.classList.add('drag');}));
  ['dragleave','drop'].forEach(ev=>drop.addEventListener(ev,e=>{e.preventDefault();drop.classList.remove('drag');}));
  drop.addEventListener('drop', e=>{ const f=e.dataTransfer.files && e.dataTransfer.files[0]; if(f) loadModFile(f); });
  el('btnStart').addEventListener('click', startRace);
  renderCars(); renderTracks();
}

// ---------------- fluxo da corrida ----------------
function startRace(){
  readSettings();
  initAudio();
  applyEnvironment(settings.time);
  el('loading').classList.remove('hidden');
  setTimeout(()=>{
    setupRace();
    el('loading').classList.add('hidden');
    el('garage').classList.add('hidden');
    el('finishOverlay').classList.add('hidden');
    el('pauseOverlay').classList.add('hidden');
    el('hud').classList.remove('hidden');
    camMode=0; camYawSm=null;
    state='countdown';
    countdownT=3.8;
    showMsg('3', 800);
  },30);
}
let countdownT=0;
function togglePause(){
  if(state==='racing'||state==='countdown'){
    pausedFrom=state; state='paused';
    el('pauseOverlay').classList.remove('hidden');
    if(audio) audio.master.gain.setTargetAtTime(0.0, audio.ctx.currentTime, 0.05);
  } else if(state==='paused'){
    state=pausedFrom;
    el('pauseOverlay').classList.add('hidden');
  }
}
function backToGarage(){
  state='garage';
  el('pauseOverlay').classList.add('hidden');
  el('finishOverlay').classList.add('hidden');
  el('hud').classList.add('hidden');
  el('garage').classList.remove('hidden');
  if(audio) audio.master.gain.setTargetAtTime(0.0, audio.ctx.currentTime, 0.05);
  readSettings(); setupRace();
}
function finishRace(){
  state='finished';
  const pos=rankOf();
  el('finishTitle').textContent = pos===1? '🏆 VITÓRIA!' : `FIM — P${pos}`;
  el('finishText').textContent=
    `Posição final: P${pos} de ${opponents.length+1}\n`+
    `Melhor volta: ${fmtTime(bestLap)}\n`+
    `Tempo total: ${fmtTime(raceTime)}\n`+
    `Dano BeamNG: ${Math.round((player.beam?player.beam.damage01():0)*100)}% · Desgaste de pneu: ${Math.round((player.wear||0)*100)}%`;
  el('finishOverlay').classList.remove('hidden');
  showMsg('BANDEIRADA',1800);
}
el('btnResume').addEventListener('click', togglePause);
el('btnPauseHud').addEventListener('click', togglePause);
el('btnRepair').addEventListener('click', ()=>{ if(player){ player.beam.reset(); toast('Carro reparado: nós/vigas BeamNG restaurados.'); }});
el('btnRestart').addEventListener('click', ()=>{ el('pauseOverlay').classList.add('hidden'); startRace(); });
el('btnGarage').addEventListener('click', backToGarage);
el('btnGarage2').addEventListener('click', backToGarage);
el('btnAgain').addEventListener('click', ()=>{ el('finishOverlay').classList.add('hidden'); startRace(); });

// ---------------- loop principal ----------------
const clock=new THREE.Clock();
let accumulator=0;
const FIXED_DT=1/240; // física a 240 Hz (alvo de motor 3 GHz: passo fixo, substeps curtos)
let fpsFrames=0, fpsTime=0, physStepsShown=0, minimapTimer=0;
let lastCountdownShown=-1;

function updateRaceProgress(){
  const nn=updateTrackRelation(player, 40);
  const cont=nn.sample.arc+nn.along;
  const d=wrappedDelta(cont, player.prevArcCont, track.length);
  player.totalDist+=d;
  player.prevArcCont=cont;
  // voltas
  const L=track.length;
  const lapIndex=Math.floor(player.totalDist/L);
  if(player._lapIndex===undefined) player._lapIndex=lapIndex;
  if(lapIndex>player._lapIndex){
    const lapTime=raceTime-lapStartT;
    lastLap=lapTime;
    if(player._lapIndex>=0 && lapTime>10){ if(!bestLap||lapTime<bestLap) bestLap=lapTime; }
    lapStartT=raceTime;
    player._lapIndex=lapIndex;
    const lapNum=lapIndex+1;
    if(settings.laps<99 && lapNum>=settings.laps){
      // cruzou a linha completando a última volta
      if(player.totalDist>=settings.laps*L){ finishRace(); return; }
    }
    if(lapNum>=1) showMsg(`VOLTA ${lapNum+1}`, 1300);
    if(settings.laps<99 && lapNum===settings.laps-1) showMsg('ÚLTIMA VOLTA',1400);
  }
}
function animate(){
  requestAnimationFrame(animate);
  const rawDt=clock.getDelta();
  const dt=Math.min(rawDt, 0.05);
  fpsFrames++; fpsTime+=rawDt;
  if(fpsTime>=0.5){
    const fps=Math.round(fpsFrames/fpsTime);
    el('menuFps').textContent=fps+' fps';
    fpsFrames=0; fpsTime=0;
  }
  const tNow=performance.now();

  if(state==='countdown'){
    countdownT-=dt;
    const n=Math.ceil(countdownT-0.8);
    if(n!==lastCountdownShown && n>=1 && n<=3){ showMsg(String(n),750); lastCountdownShown=n; }
    if(countdownT<=0.8 && lastCountdownShown!==0){ showMsg('GO!',1000); lastCountdownShown=0; state='racing'; raceTime=0; lapStartT=0; }
    const inp=readInput();
    // acelerações só para o ronco do motor (sem sair do grid)
    if(player){ player.rpmFrac=lerp(player.rpmFrac, 0.25+0.55*inp.throttle, 1-Math.exp(-dt*8)); player.inputNow=inp; }
    updateAudio(player?player.rpmFrac:0, inp.throttle, 0);
  }
  else if(state==='racing'){
    raceTime+=dt;
    const inp=readInput();
    player.drsOn = !!( (keys.drs||touch.drs) && (player.spec.drs||player.spec.pushToPass) && Math.abs(player.u)>12 );
    accumulator+=dt;
    let steps=0;
    while(accumulator>=FIXED_DT && steps<40){
      physicsStep(FIXED_DT, inp);
      accumulator-=FIXED_DT; steps++;
      physStepsShown++;
    }
    if(steps>=40) accumulator=0;
    updateRaceProgress();
    updateAI(dt);
    if(state==='racing') updateAudio(player.rpmFrac||0, inp.throttle, player.u||0);
  }
  else if(state==='finished'){
    // deixa rodar em câmera lenta atrás do carro
    updateAI(dt*0.3);
    if(player) player.vel.multiplyScalar(1-dt*0.6);
  }

  // --- visuais do jogador ---
  if(player && track){
    player.vehicle.position.copy(player.pos);
    player.vehicle.rotation.set(0,player.yaw,0);
    // inclinação/picapada da carroceria (suspensão)
    const targetPitch=clamp((player.axPrev||0)*0.0045,-0.045,0.06);
    const targetRoll=clamp(-(player.latPrev||0)*0.0038,-0.05,0.05);
    player.bodyPitch=lerp(player.bodyPitch||0,targetPitch,1-Math.exp(-dt*9));
    player.bodyRoll=lerp(player.bodyRoll||0,targetRoll,1-Math.exp(-dt*9));
    let bounce=0;
    if(player.onKerb) bounce=Math.sin(tNow*0.09)*0.018;
    if(player.onGrass) bounce=Math.sin(tNow*0.11)*0.03+Math.random()*0.004;
    player.tilt.rotation.set(player.bodyPitch,0,player.bodyRoll);
    player.tilt.position.y=bounce - clamp(Math.abs(player.axPrev||0)*0.0012,0,0.03);
    // rodas
    const w=player.wheels;
    if(w){
      const spin=(player.u/Math.max(0.15, player.model.userData.radius||0.35))*dt;
      ['FL','FR','RL','RR'].forEach(k=>{ if(w[k]) w[k].spin.rotation.x-=spin; });
      if(w.FL){ w.FL.steer.rotation.y=player.steer||0; }
      if(w.FR){ w.FR.steer.rotation.y=player.steer||0; }
    }
    // DRS / aba da asa
    if(player.rearFlap && player.flapBase!=null){
      const target=player.drsOn? player.flapBase*0.22 : player.flapBase;
      player.rearFlap.rotation.x=lerp(player.rearFlap.rotation.x,target,1-Math.exp(-dt*7));
    }
    // luz de chuva F1 piscando
    if(player.rainMat) player.rainMat.emissiveIntensity = (Math.sin(tNow*0.012)>0)? 2.4:0.25;
    // dano BeamNG também entorta a asa (efeito visual)
    const regs=player.beam.regionDamage();
    if(player.rearFlap) player.rearFlap.rotation.z=clamp(regs.rear*0.6,-0.1,0.1);
    player.beam.update(dt);
    // CFD
    if(state==='garage') player.cfd.update(dt, 42); // túnel de vento na garagem
    else player.cfd.update(dt, player.u||0);
    // Y do carro segue a pista (elevação) suavizado pela zebra
    if(player.sample) player.pos.y=player.sample.p.y;
    player.vehicle.position.y=player.pos.y;
  }
  // sol segue o carro (sombras nítidas)
  if(player){
    const c=player.vehicle.position;
    sun.position.copy(c).addScaledVector(sunDir,180);
    sun.target.position.copy(c);
    sun.target.updateMatrixWorld();
  }
  sky.position.copy(camera.position);
  updateCamera(dt);
  if(state==='racing'||state==='countdown'){
    updateHUD();
    minimapTimer-=dt;
    if(minimapTimer<=0){ drawMinimap(); minimapTimer=0.12; }
    el('frameInfo').textContent=rawDt? `${(rawDt*1000).toFixed(1)} ms`:'—';
    el('physInfo').textContent='240 Hz';
  }
  renderer.render(scene,camera);
}

// ---------------- boot ----------------
function boot(){
  bindGarageUI();
  readSettings();
  applyEnvironment('day');
  el('loading').classList.remove('hidden');
  setTimeout(()=>{
    setupRace();
    camMode=0;
    el('loading').classList.add('hidden');
    animate();
  },40);
  addEventListener('resize', ()=>{
    camera.aspect=innerWidth/innerHeight;
    camera.updateProjectionMatrix();
    renderer.setSize(innerWidth,innerHeight);
  });
}
boot();
