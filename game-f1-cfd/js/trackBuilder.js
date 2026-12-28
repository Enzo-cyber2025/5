// =====================================================================
// PISTAS REAIS modeladas à mão (data.js): pontos de controle escritos à mão
// sobre o traçado real viram a malha (asfalto, zebras, muros, arquibancadas).
// Nada de circuito gerado aleatoriamente.
// =====================================================================
import * as THREE from 'three';

function asphaltTexture(){
  const c=document.createElement('canvas'); c.width=c.height=256;
  const x=c.getContext('2d');
  x.fillStyle='#34363a'; x.fillRect(0,0,256,256);
  let seed=1234567; const rnd=()=>{ seed=(seed*1103515245+12345)&0x7fffffff; return seed/0x7fffffff; };
  for(let i=0;i<9000;i++){
    const g=40+rnd()*55;
    x.fillStyle=`rgba(${g},${g},${g+6},${0.25+rnd()*0.4})`;
    x.fillRect(rnd()*256, rnd()*256, 1.6, 1.6);
  }
  // marcas de pneu longitudinais
  x.fillStyle='rgba(0,0,0,0.18)';
  [70,92,164,186].forEach(px=> x.fillRect(px,0,10,256));
  const t=new THREE.CanvasTexture(c);
  t.wrapS=t.wrapT=THREE.RepeatWrapping; t.anisotropy=8;
  return t;
}
function grassTexture(){
  const c=document.createElement('canvas'); c.width=c.height=256;
  const x=c.getContext('2d');
  x.fillStyle='#2e6b24'; x.fillRect(0,0,256,256);
  let seed=987654; const rnd=()=>{ seed=(seed*1103515245+12345)&0x7fffffff; return seed/0x7fffffff; };
  for(let i=0;i<7000;i++){
    const g=70+rnd()*70;
    x.fillStyle=`rgba(${30+rnd()*30},${g},${25+rnd()*30},0.5)`;
    x.fillRect(rnd()*256, rnd()*256, 2, 3);
  }
  const t=new THREE.CanvasTexture(c);
  t.wrapS=t.wrapT=THREE.RepeatWrapping; t.repeat.set(600,600); t.anisotropy=4;
  return t;
}
function textBoardTexture(text, sub, bg='#111318', fg='#ffffff', accent='#e10600'){
  const c=document.createElement('canvas'); c.width=1024; c.height=256;
  const x=c.getContext('2d');
  x.fillStyle=bg; x.fillRect(0,0,1024,256);
  x.fillStyle=accent; x.fillRect(0,208,1024,48);
  x.fillStyle=fg; x.font='bold 92px Arial'; x.textAlign='center';
  x.fillText(text,512,118);
  x.font='42px Arial'; x.fillStyle='#c8ccd4'; x.fillText(sub,512,180);
  const t=new THREE.CanvasTexture(c); t.anisotropy=8; return t;
}
function checkerTexture(){
  const c=document.createElement('canvas'); c.width=256; c.height=64;
  const x=c.getContext('2d');
  for(let i=0;i<16;i++) for(let j=0;j<4;j++){ x.fillStyle=(i+j)%2? '#111':'#f5f5f5'; x.fillRect(i*16,j*16,16,16); }
  const t=new THREE.CanvasTexture(c); return t;
}

export function buildTrack(def){
  const group=new THREE.Group();
  const pts=def.points.map(p=>new THREE.Vector3(p[0], p[2]||0, p[1]));
  const curve=new THREE.CatmullRomCurve3(pts, true, 'centripetal');
  const length=curve.getLength();
  const N=Math.max(700, Math.min(2400, Math.round(length/5)));
  const samples=[];
  let arc=0, prev=null;
  for(let i=0;i<N;i++){
    const u=i/N;
    const p=curve.getPointAt(u);
    const tan=curve.getTangentAt(u).normalize();
    const left=new THREE.Vector3(tan.z,0,-tan.x).normalize(); // esquerda do piloto
    if(prev) arc+=p.distanceTo(prev.p);
    const s={i,u,p,tan,left,arc};
    samples.push(s); prev=s;
  }
  // curvatura (sinal) + linha ideal suavizada (dois passes circulares)
  samples.forEach((s,i)=>{
    const a=samples[(i-1+N)%N].tan, b=samples[(i+1)%N].tan;
    s.curv = (a.z*b.x - a.x*b.z); // sinal da guinada
  });
  const half=def.width/2;
  let offs=samples.map(s=> THREE.MathUtils.clamp(-s.curv*2600, -half*0.55, half*0.55));
  for(let pass=0;pass<3;pass++){
    offs=offs.map((o,i)=>{
      let sum=0; const R=14;
      for(let k=-R;k<=R;k++) sum+=offs[(i+k+N)%N];
      return sum/(2*R+1);
    });
  }
  samples.forEach((s,i)=>{ s.raceOffset=offs[i]; });

  // ---- grama ----
  const bounds={minX:1e9,maxX:-1e9,minZ:1e9,maxZ:-1e9};
  pts.forEach(p=>{ bounds.minX=Math.min(bounds.minX,p.x); bounds.maxX=Math.max(bounds.maxX,p.x);
                   bounds.minZ=Math.min(bounds.minZ,p.z); bounds.maxZ=Math.max(bounds.maxZ,p.z); });
  const gw=(bounds.maxX-bounds.minX)+900, gd=(bounds.maxZ-bounds.minZ)+900;
  const ground=new THREE.Mesh(new THREE.PlaneGeometry(gw,gd),
    new THREE.MeshStandardMaterial({map:grassTexture(), roughness:1}));
  ground.rotation.x=-Math.PI/2;
  ground.position.set((bounds.minX+bounds.maxX)/2,-0.08,(bounds.minZ+bounds.maxZ)/2);
  ground.receiveShadow=true; group.add(ground);

  // ---- asfalto (fita ao longo da curva) ----
  const showY=(s)=>s.p.y+0.02;
  function ribbon(offsetCenter, width, yFn, mat, uvScale=0.12){
    const posArr=[], uvArr=[], idxArr=[];
    samples.forEach((s,i)=>{
      const c=s.p.clone().addScaledVector(s.left, offsetCenter);
      const l=c.clone().addScaledVector(s.left,-width/2); l.y=yFn(s);
      const r=c.clone().addScaledVector(s.left, width/2); r.y=yFn(s);
      posArr.push(l.x,l.y,l.z, r.x,r.y,r.z);
      uvArr.push(0, s.arc*uvScale, 1, s.arc*uvScale);
      if(i>0){ const a=(i-1)*2; idxArr.push(a,a+2,a+1, a+1,a+2,a+3); }
    });
    // fecha a volta
    const a=(N-1)*2; idxArr.push(a,0,a+1, a+1,0,1);
    const g=new THREE.BufferGeometry();
    g.setAttribute('position', new THREE.Float32BufferAttribute(posArr,3));
    g.setAttribute('uv', new THREE.Float32BufferAttribute(uvArr,2));
    g.setIndex(idxArr); g.computeVertexNormals();
    const m=new THREE.Mesh(g,mat); m.receiveShadow=true; return m;
  }
  const asphaltTex=asphaltTexture();
  const asphalt=ribbon(0, def.width, showY, new THREE.MeshStandardMaterial({map:asphaltTex, roughness:0.92, metalness:0.02}));
  group.add(asphalt);

  // linhas brancas das bordas
  const lineMat=new THREE.MeshBasicMaterial({color:0xf2f2f2});
  [-1,1].forEach(side=>{
    group.add(ribbon(side*(half-0.22), 0.22, s=>s.p.y+0.045, lineMat));
  });

  // ---- zebras vermelha/brancas (segmentos) ----
  function kerbStrip(sideSign){
    const posArr=[], colArr=[], idxArr=[];
    const KW=1.05;
    const segEvery=2; // um segmento ~10 m
    for(let seg=0; seg<Math.ceil(N/segEvery); seg++){
      const i0=seg*segEvery, i1=Math.min(N-1,i0+segEvery);
      const s0=samples[i0%N], s1=samples[i1%N];
      const segIdx=((i0+segEvery)%N)===0;
      const c = segIdx? null : ((Math.floor(s0.arc/9)%2===0)? new THREE.Color(0xd40000): new THREE.Color(0xf2f2f2));
      const col = c || new THREE.Color(0xf2f2f2);
      const base=posArr.length/3;
      [[s0,0],[s0,1],[s1,0],[s1,1]].forEach(([s,side])=>{
        const inner=sideSign*(half);
        const outer=sideSign*(half+KW);
        const off= side===0? inner: outer;
        const p=s.p.clone().addScaledVector(s.left,off);
        posArr.push(p.x, s.p.y+0.035, p.z);
        colArr.push(col.r,col.g,col.b);
      });
      idxArr.push(base,base+1,base+2, base+1,base+3,base+2);
    }
    const g=new THREE.BufferGeometry();
    g.setAttribute('position', new THREE.Float32BufferAttribute(posArr,3));
    g.setAttribute('color', new THREE.Float32BufferAttribute(colArr,3));
    g.setIndex(idxArr); g.computeVertexNormals();
    const m=new THREE.Mesh(g,new THREE.MeshStandardMaterial({vertexColors:true, roughness:0.8, side:THREE.DoubleSide}));
    m.receiveShadow=true; return m;
  }
  group.add(kerbStrip(-1)); group.add(kerbStrip(1));

  // ---- muros de proteção (fita vertical, alternando cores) ----
  function wallStrip(sideSign){
    const posArr=[], colArr=[], idxArr=[];
    const off=sideSign*(half+2.4), H=0.95;
    for(let seg=0; seg<N; seg++){
      const s0=samples[seg], s1=samples[(seg+1)%N];
      const col=(Math.floor(s0.arc/14)%2===0)? new THREE.Color(0xe8e8e8): new THREE.Color(0xc8102e);
      const base=posArr.length/3;
      [[s0,0],[s0,1],[s1,0],[s1,1]].forEach(([s,top])=>{
        const p=s.p.clone().addScaledVector(s.left,off);
        posArr.push(p.x, s.p.y + (top? H:0), p.z);
        const cc=col.clone(); if(!top) cc.multiplyScalar(0.75);
        colArr.push(cc.r,cc.g,cc.b);
      });
      idxArr.push(base,base+1,base+2, base+1,base+3,base+2);
    }
    const g=new THREE.BufferGeometry();
    g.setAttribute('position', new THREE.Float32BufferAttribute(posArr,3));
    g.setAttribute('color', new THREE.Float32BufferAttribute(colArr,3));
    g.setIndex(idxArr); g.computeVertexNormals();
    const m=new THREE.Mesh(g,new THREE.MeshStandardMaterial({vertexColors:true, roughness:0.7, side:THREE.DoubleSide}));
    m.castShadow=false; m.receiveShadow=true; return m;
  }
  group.add(wallStrip(-1)); group.add(wallStrip(1));

  // ---- linha de chegada + grid ----
  const s0=samples[0];
  const startLine=new THREE.Mesh(new THREE.PlaneGeometry(def.width,2.2),
    new THREE.MeshBasicMaterial({map:checkerTexture()}));
  startLine.rotation.order='YXZ';
  startLine.rotation.y=Math.atan2(s0.tan.x,s0.tan.z)+Math.PI/2;
  startLine.rotation.x=-Math.PI/2;
  startLine.position.copy(s0.p).y+=0.06;
  group.add(startLine);
  const gridMat=new THREE.MeshBasicMaterial({color:0xffffff, transparent:true, opacity:0.75});
  for(let r=0;r<8;r++){
    [-1,1].forEach(side=>{
      const idx=((N - 12 - r*7)%N+N)%N;
      const s=samples[idx];
      const slot=new THREE.Mesh(new THREE.PlaneGeometry(2.6,5.2), gridMat);
      slot.rotation.order='YXZ';
      slot.rotation.y=Math.atan2(s.tan.x,s.tan.z)+Math.PI/2;
      slot.rotation.x=-Math.PI/2;
      const p=s.p.clone().addScaledVector(s.left, side*(def.width*0.22));
      slot.position.set(p.x, p.y+0.05, p.z);
      group.add(slot);
    });
  }

  // ---- arquibancadas + prédio de boxes (posições à mão junto da reta principal) ----
  const standMat=new THREE.MeshStandardMaterial({color:0x8a8f98, roughness:0.8});
  const roofMat=new THREE.MeshStandardMaterial({color:0x2b2f36, roughness:0.6});
  function grandstand(uOffset, sideSign, len=90){
    const idx=Math.floor(uOffset*N)%N;
    const s=samples[idx];
    const g2=new THREE.Group();
    const base=s.p.clone().addScaledVector(s.left, sideSign*(half+16));
    g2.position.copy(base); g2.position.y=s.p.y;
    g2.rotation.y=Math.atan2(s.tan.x,s.tan.z);
    for(let tI=0;tI<6;tI++){
      const tier=new THREE.Mesh(new THREE.BoxGeometry(2.6,1.1,len), standMat);
      tier.position.set(sideSign*(tI*2.2), 1.2+tI*1.05, 0);
      tier.castShadow=true; tier.receiveShadow=true; g2.add(tier);
      const seat=new THREE.Mesh(new THREE.BoxGeometry(0.6,0.25,len),
        new THREE.MeshStandardMaterial({color: tI%2? 0xd40000:0x2456a8, roughness:0.7}));
      seat.position.set(sideSign*(tI*2.2-0.8), 1.85+tI*1.05, 0);
      g2.add(seat);
    }
    const roof=new THREE.Mesh(new THREE.BoxGeometry(17,0.25,len), roofMat);
    roof.position.set(sideSign*5.5,9.5,0); roof.rotation.z=-sideSign*0.18; roof.castShadow=true; g2.add(roof);
    [-len/2+4,0,len/2-4].forEach(z=>{
      const post=new THREE.Mesh(new THREE.CylinderGeometry(0.35,0.35,9.5,10), standMat);
      post.position.set(sideSign*11,4.75,z); g2.add(post);
    });
    return g2;
  }
  group.add(grandstand(0.015,-1,110));
  group.add(grandstand(0.045,-1,80));
  group.add(grandstand(0.03,1,95));
  // prédio de boxes
  {
    const s=samples[Math.floor(N*0.0)];
    const pit=new THREE.Group();
    const base=s.p.clone().addScaledVector(s.left, -(half+26));
    pit.position.set(base.x, s.p.y, base.z);
    pit.rotation.y=Math.atan2(s.tan.x,s.tan.z);
    const b=new THREE.Mesh(new THREE.BoxGeometry(14,10,150), new THREE.MeshStandardMaterial({color:0xd8dbe0, roughness:0.55}));
    b.position.y=5; b.castShadow=true; b.receiveShadow=true; pit.add(b);
    const glassB=new THREE.Mesh(new THREE.BoxGeometry(0.3,3,146), new THREE.MeshStandardMaterial({color:0x18324a, metalness:0.6, roughness:0.15}));
    glassB.position.set(7.1,7.6,0); pit.add(glassB);
    for(let i=0;i<11;i++){
      const door=new THREE.Mesh(new THREE.BoxGeometry(0.4,5.5,9), new THREE.MeshStandardMaterial({color:0x39404a, roughness:0.6}));
      door.position.set(7.1,2.8,-65+i*13); pit.add(door);
    }
    group.add(pit);
  }
  // placas com nome da pista na reta principal
  {
    const boardTex=textBoardTexture(def.name.toUpperCase(), `${def.country} · ${def.lapKm}`);
    [0.02,0.07].forEach((u,bi)=>{
      const s=samples[Math.floor(u*N)];
      const board=new THREE.Mesh(new THREE.PlaneGeometry(46,11.5),
        new THREE.MeshBasicMaterial({map:boardTex, side:THREE.DoubleSide}));
      const sideSign= bi===0? -1: 1;
      const p=s.p.clone().addScaledVector(s.left, sideSign*(half+13));
      board.position.set(p.x, s.p.y+7, p.z);
      board.lookAt(s.p.x, s.p.y+6, s.p.z);
      if(sideSign>0) board.rotateY(Math.PI);
      group.add(board);
      [-19,19].forEach(dx=>{
        const post=new THREE.Mesh(new THREE.CylinderGeometry(0.4,0.4,7,8), roofMat);
        const pp=p.clone().addScaledVector(s.tan,dx);
        post.position.set(pp.x, s.p.y+3.5, pp.z); group.add(post);
      });
    });
  }
  // refletores/postes de luz nas curvas nomeadas (posições dos pontos à mão)
  const poleLight=(s, sideSign)=>{
    const p=s.p.clone().addScaledVector(s.left, sideSign*(half+4));
    const g2=new THREE.Group(); g2.position.set(p.x,s.p.y,p.z);
    const pole=new THREE.Mesh(new THREE.CylinderGeometry(0.18,0.25,11,8), roofMat);
    pole.position.y=5.5; pole.castShadow=true; g2.add(pole);
    const head=new THREE.Mesh(new THREE.BoxGeometry(2.4,0.5,0.4),
      new THREE.MeshStandardMaterial({color:0x111111, emissive:0xfff6d8, emissiveIntensity:0.7}));
    head.position.set(0,11.1,0); head.lookAt(g2.position.x - s.tan.x*5, 11, g2.position.z - s.tan.z*5); g2.add(head);
    return g2;
  };
  (def.corners||[]).forEach((c,ci)=>{
    const cp=pts[c.i % pts.length];
    let best=samples[0], bd=1e18;
    samples.forEach(s=>{ const d=s.p.distanceToSquared(cp); if(d<bd){bd=d;best=s;} });
    group.add(poleLight(best, ci%2? 1:-1));
    group.add(poleLight(best, ci%2? -1: 1));
  });
  // pilhas de pneus nos ápices (fora da curva, pela curvatura à mão da malha)
  const tireGeo=new THREE.TorusGeometry(0.42,0.20,8,16);
  const tireMats=[new THREE.MeshStandardMaterial({color:0x151515,roughness:0.95}),
                  new THREE.MeshStandardMaterial({color:0xc8102e,roughness:0.9}),
                  new THREE.MeshStandardMaterial({color:0xf0f0f0,roughness:0.9})];
  const stackGroup=new THREE.Group();
  for(let i=0;i<N;i+=Math.floor(N/46)){
    const s=samples[i];
    if(Math.abs(s.curv)<0.012) continue;
    const outside = s.curv>0? 1:-1; // fora da curva
    const base=s.p.clone().addScaledVector(s.left, outside*(half+3.4));
    for(let k=0;k<3;k++){
      const t=new THREE.Mesh(tireGeo, tireMats[k%3]);
      t.rotation.x=Math.PI/2;
      t.position.set(base.x, s.p.y+0.25+k*0.42, base.z);
      t.castShadow=true; stackGroup.add(t);
    }
  }
  group.add(stackGroup);

  // frações das curvas nomeadas (para o HUD anunciar)
  const cornerFractions=(def.corners||[]).map(c=>{
    const cp=pts[c.i % pts.length];
    let best=samples[0], bd=1e18;
    samples.forEach(s=>{ const d=s.p.distanceToSquared(cp); if(d<bd){bd=d;best=s;} });
    return {frac: best.i/N, name:c.name, sample:best.i};
  }).sort((a,b)=>a.frac-b.frac);

  return {group, curve, samples, length, cornerFractions, bounds, halfWidth:half};
}

// busca local do sample mais próximo (janela ao redor do último índice)
export function findNearest(samples, pos, lastIdx=0, window=90){
  const N=samples.length;
  let bestIdx=((lastIdx%N)+N)%N, bestD=Infinity;
  for(let k=-window;k<=window;k++){
    const i=((bestIdx+k)%N+N)%N;
    const d=samples[i].p.distanceToSquared(pos);
    if(d<bestD){ bestD=d; bestIdx=i; }
  }
  // refinamento de vizinhos imediatos já coberto pela janela
  const s=samples[bestIdx];
  const rel=pos.clone().sub(s.p);
  const lateral=rel.dot(s.left);
  // projeta para frente/trás ao longo da tangente para o "s" contínuo
  const along=rel.dot(s.tan);
  let totalSamplesGlobal=bestIdx;
  return {idx:bestIdx, sample:s, lateral, along, dist:Math.sqrt(bestD)};
}
export function sampleAtArc(track, distMeters){
  const L=track.length, N=track.samples.length;
  const d=((distMeters%L)+L)%L;
  const f=d/L*N;
  const i=Math.floor(f)%N, j=(i+1)%N, t=f-Math.floor(f);
  const a=track.samples[i], b=track.samples[j];
  const p=a.p.clone().lerp(b.p,t);
  const tan=a.tan.clone().lerp(b.tan,t).normalize();
  const left=a.left.clone().lerp(b.left,t).normalize();
  const race=a.raceOffset*(1-t)+b.raceOffset*t;
  return {p,tan,left,raceOffset:race, idx:i, frac:(i+t)/N};
}
