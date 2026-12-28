// =====================================================================
// MODELAGEM À MÃO dos carros (sem geração procedural/aleatória).
// Cada carro é construído a partir do seu perfil explícito (data.js):
// mastros/seções desenhados à mão, asas, halo, fin, rodas e detalhes
// posicionados um a um por categoria. O mesmo perfil alimenta:
//  - a malha 3D aqui,  - os nós/vigas do BeamNG (js/beamng.js),
//  - o script Blender (blender/modelar_a_mao.py) e o CFD (FreeCAD).
// =====================================================================
import * as THREE from 'three';

const V3 = (x,y,z)=>new THREE.Vector3(x,y,z);

function loft(sections, spec, mat, opts={}){
  // sections: [[zFrac, halfWFrac, topFrac], ...] escritos à mão
  const L=spec.length, W=spec.width, H=spec.height;
  const yBot = opts.yBot ?? Math.max(0.05, H*0.08);
  const ringTemplate = opts.ring || [
    [-0.92,0.00],[-1.00,0.32],[-0.90,0.78],[-0.60,1.00],[0,1.06],[0.60,1.00],[0.90,0.78],[1.00,0.32],[0.92,0.00]
  ];
  const pos=[], idx=[], uv=[];
  sections.forEach(([zf,hwf,tf],si)=>{
    const z=zf*L, hw=hwf*W, top=tf*H;
    ringTemplate.forEach(([xf,yf],ri)=>{
      const y = yBot + (top-yBot)*yf;
      pos.push(xf*hw, y, z); uv.push(ri/(ringTemplate.length-1), si/(sections.length-1));
    });
  });
  const R=ringTemplate.length;
  for(let s=0;s<sections.length-1;s++) for(let r=0;r<R-1;r++){
    const a=s*R+r, b=a+R;
    idx.push(a,b,a+1, b,b+1,a+1);
  }
  // tampas (frente/trás) em leque
  const cap=(startS, flip)=>{
    const s = flip? sections.length-1 : 0;
    const base = pos.length/3;
    let cx=0,cy=0,cz=0;
    for(let r=0;r<R;r++){ cx+=pos[(s*R+r)*3]; cy+=pos[(s*R+r)*3+1]; cz+=pos[(s*R+r)*3+2]; }
    pos.push(cx/R,cy/R,cz/R); uv.push(0.5,0.5);
    for(let r=0;r<R-1;r++){ const a=s*R+r; if(flip) idx.push(base,a+1,a); else idx.push(base,a,a+1); }
  };
  cap(0,false); cap(0,true);
  const g=new THREE.BufferGeometry();
  g.setAttribute('position', new THREE.Float32BufferAttribute(pos,3));
  g.setAttribute('uv', new THREE.Float32BufferAttribute(uv,2));
  g.setIndex(idx); g.computeVertexNormals();
  const m=new THREE.Mesh(g,mat); m.castShadow=true; m.receiveShadow=true;
  return m;
}

function box(w,h,d,mat,x,y,z,rx=0,ry=0,rz=0){
  const m=new THREE.Mesh(new THREE.BoxGeometry(w,h,d),mat);
  m.position.set(x,y,z); m.rotation.set(rx,ry,rz); m.castShadow=true; m.receiveShadow=true;
  return m;
}
// Prisma fino desenhado à mão num plano (z,y) — usado na barbatana de tubarão etc.
function prism(pointsZY, thickness, mat){
  const shape=new THREE.Shape();
  pointsZY.forEach(([z,y],i)=> i===0? shape.moveTo(z,y) : shape.lineTo(z,y));
  const g=new THREE.ExtrudeGeometry(shape,{depth:thickness,bevelEnabled:false});
  g.rotateY(-Math.PI/2); // shape X(=z longitudinal) -> mundo Z; espessura -> X
  g.translate(thickness/2,0,0);
  const m=new THREE.Mesh(g,mat); m.castShadow=true; return m;
}
function wingGroup(width, chord, mat, accentMat, opts={}){
  const g=new THREE.Group();
  const main=box(width,0.035,chord,mat,0,0,0);
  const flap=new THREE.Group(); flap.position.set(0,0.045, chord*0.46);
  const flapMesh=box(width*0.96,0.03,chord*0.55,accentMat,0,0,chord*0.22);
  flap.add(flapMesh); flap.rotation.x=-(opts.flapAngle||18)*Math.PI/180;
  g.add(main,flap);
  if(opts.endplates!==false){
    const ep=0.16;
    [-width/2,width/2].forEach(x=>{
      const p=box(0.025,ep,chord*1.5,accentMat,x,-ep*0.25,chord*0.15);
      g.add(p);
    });
  }
  g.userData.flap=flap;
  return g;
}
function makeWheel(spec, tireW, radius, mats){
  const steer=new THREE.Group();
  const spin=new THREE.Group();
  const tireLen=tireW;
  const tire=new THREE.Mesh(new THREE.CylinderGeometry(radius,radius,tireLen,28), mats.tire);
  tire.rotation.z=Math.PI/2; tire.castShadow=true;
  const side=new THREE.Mesh(new THREE.CylinderGeometry(radius*0.99,radius*0.99,tireLen*0.96,28), mats.tireSide);
  side.rotation.z=Math.PI/2;
  const rim=new THREE.Mesh(new THREE.CylinderGeometry(radius*0.58,radius*0.58,tireLen*1.02,20), mats.rim);
  rim.rotation.z=Math.PI/2; rim.castShadow=true;
  spin.add(tire,rim);
  // 5 raios desenhados à mão
  for(let i=0;i<5;i++){
    const sp=box(tireLen*1.05, radius*1.02, radius*0.16, mats.rim, 0,0,0);
    sp.rotation.x=i*Math.PI/5;
    spin.add(sp);
  }
  const hub=new THREE.Mesh(new THREE.CylinderGeometry(radius*0.18,radius*0.18,tireLen*1.12,12), mats.carbon);
  hub.rotation.z=Math.PI/2; spin.add(hub);
  steer.add(spin);
  return {steer, spin};
}
function numberDecal(number, accent){
  const c=document.createElement('canvas'); c.width=c.height=256;
  const x=c.getContext('2d');
  x.clearRect(0,0,256,256);
  x.fillStyle='#ffffff'; x.beginPath(); x.arc(128,128,112,0,Math.PI*2); x.fill();
  x.lineWidth=10; x.strokeStyle=accent; x.stroke();
  x.fillStyle='#111111'; x.font='bold 118px Arial'; x.textAlign='center'; x.textBaseline='middle';
  x.fillText(String(number),128,138);
  const tex=new THREE.CanvasTexture(c); tex.anisotropy=4;
  const m=new THREE.MeshBasicMaterial({map:tex,transparent:true});
  return new THREE.Mesh(new THREE.PlaneGeometry(0.42,0.42), m);
}

// Nós do corpo (para o BeamNG): grade desenhada sobre o perfil à mão.
export function bodyNodesFor(spec){
  const nodes=[];
  spec.profile.forEach(([zf,hwf,tf],si)=>{
    [-1,-0.5,0,0.5,1].forEach((xf,xi)=>{
      nodes.push({
        p: V3(xf*hwf*spec.width, Math.max(0.06,tf*spec.height*(xi===2?1:0.72)), zf*spec.length),
        si, xi
      });
    });
  });
  return nodes;
}

export function buildCar(spec){
  const group=new THREE.Group();
  const paint=new THREE.MeshPhysicalMaterial({color:new THREE.Color(spec.color), metalness:0.55, roughness:0.30,
    clearcoat:1.0, clearcoatRoughness:0.08, envMapIntensity:1.25});
  const accent=new THREE.MeshPhysicalMaterial({color:new THREE.Color(spec.accent), metalness:0.4, roughness:0.35,
    clearcoat:0.8, clearcoatRoughness:0.15, envMapIntensity:1.1});
  const carbon=new THREE.MeshStandardMaterial({color:0x15171a, metalness:0.35, roughness:0.5});
  const glass=new THREE.MeshPhysicalMaterial({color:0x0e1a24, metalness:0.1, roughness:0.05, transparent:true, opacity:0.72, envMapIntensity:1.6});
  const dark=new THREE.MeshStandardMaterial({color:0x0a0a0c, roughness:0.85, metalness:0.1});
  const mats={paint,accent,carbon,glass,dark,
    tire:new THREE.MeshStandardMaterial({color:0x111111, roughness:0.95}),
    tireSide:new THREE.MeshStandardMaterial({color:0x1b1b1b, roughness:0.9}),
    rim:new THREE.MeshStandardMaterial({color:0xb8bcc2, metalness:0.9, roughness:0.25})};
  const L=spec.length,W=spec.width,H=spec.height;
  const isF1=spec.cat==='F1', isIndy=spec.cat==='INDY', isGT=spec.cat==='GT';

  // --- corpo principal (loft do perfil desenhado à mão) ---
  const body=loft(spec.profile, spec, paint, {yBot: isF1?0.055:0.09});
  group.add(body);

  // --- assoalho / difusor ---
  const floor=box(W*0.92,0.035,L*0.86,carbon,0,0.055,0.02*L);
  group.add(floor);
  const diffuser=box(W*0.62,0.02,L*0.16,dark,0,0.16,L*0.44,-0.42);
  group.add(diffuser);
  for(let i=-2;i<=2;i++) group.add(box(0.02,0.13,L*0.15,dark, i*W*0.11,0.15,L*0.45,-0.42));

  // --- cockpit / cabine ---
  if(isF1){
    // banheira escura + piloto (capacete desenhado à mão fica sob o halo)
    const tub=loft([[-0.24,0.30,0.62],[-0.05,0.36,0.70],[0.16,0.34,0.68],[0.30,0.26,0.60]], spec, dark, {yBot:H*0.42});
    group.add(tub);
    const helmet=new THREE.Mesh(new THREE.SphereGeometry(0.145,20,16), accent);
    helmet.position.set(0,H*0.78,L*0.02); helmet.castShadow=true; group.add(helmet);
    // halo: tubo seguindo pontos à mão
    const haloPts=[V3(0,H*0.92,-L*0.16),V3(-W*0.20,H*0.88,-L*0.10),V3(-W*0.22,H*0.84,L*0.06),V3(-W*0.10,H*0.90,L*0.18),
                   V3(0,H*0.94,L*0.20),V3(W*0.10,H*0.90,L*0.18),V3(W*0.22,H*0.84,L*0.06),V3(W*0.20,H*0.88,-L*0.10),V3(0,H*0.92,-L*0.16)];
    const halo=new THREE.Mesh(new THREE.TubeGeometry(new THREE.CatmullRomCurve3(haloPts),32,0.035,10), carbon);
    halo.castShadow=true; group.add(halo);
    // barbatana de tubarão (prisma fino, pontos à mão)
    const fin=prism([[L*0.08,H*0.80],[L*0.30,H*1.02],[L*0.47,H*0.96],[L*0.49,H*0.66]],0.025,paint);
    group.add(fin);
    // bocas laterais (sidepods) em caixas afuniladas desenhadas à mão
    [-1,1].forEach(s=>{
      const pod=box(W*0.20,H*0.34,L*0.34,paint, s*W*0.42,H*0.34, L*0.10);
      pod.rotation.y=s*0.05; group.add(pod);
      const inlet=box(W*0.16,H*0.20,0.03,dark, s*W*0.435,H*0.36,-L*0.06);
      group.add(inlet);
      // espelho
      group.add(box(0.03,0.05,0.12,carbon, s*W*0.26,H*0.86,-L*0.14));
    });
    // câmeras T-cam
    group.add(box(0.16,0.03,0.05,accent,0,H*1.0,-L*0.02));
  }
  if(isIndy){
    const tub=loft([[-0.26,0.28,0.60],[-0.04,0.34,0.68],[0.18,0.32,0.66]], spec, dark, {yBot:H*0.44});
    group.add(tub);
    const helmet=new THREE.Mesh(new THREE.SphereGeometry(0.145,20,16), accent);
    helmet.position.set(0,H*0.80,L*0.0); helmet.castShadow=true; group.add(helmet);
    // aeroscreen (IndyCar atual)
    const screen=box(W*0.34,H*0.30,0.03,glass,0,H*0.92,-L*0.13,-0.5);
    group.add(screen);
    const fin=prism([[L*0.10,H*0.78],[L*0.34,H*0.98],[L*0.48,H*0.90],[L*0.48,H*0.64]],0.025,paint);
    group.add(fin);
    [-1,1].forEach(s=>{
      group.add(box(0.03,0.05,0.12,carbon, s*W*0.24,H*0.84,-L*0.12));
      group.add(box(W*0.18,H*0.26,L*0.30,paint, s*W*0.40,H*0.32,L*0.08));
    });
  }
  if(isGT || spec.cat==='RUA'){
    // cabine de vidro (loft menor sobre o corpo)
    const cabinProfile= isGT
      ? [[-0.20,0.34,0.66],[-0.02,0.42,0.92],[0.20,0.40,0.96],[0.34,0.30,0.74]]
      : [[-0.22,0.32,0.70],[-0.02,0.40,0.98],[0.22,0.38,0.96],[0.36,0.28,0.76]];
    const cabin=loft(cabinProfile, {...spec, height:H*1.02}, glass, {yBot:H*0.46});
    group.add(cabin);
    // faixa central de corrida (GT) / detalhe lateral
    if(isGT) group.add(box(W*0.16,0.012,L*0.78,accent,0,H*1.005,0));
  }

  // --- asas ---
  let frontWing, rearWing, rearFlap;
  if(isF1){
    frontWing=wingGroup(spec.wingF,0.42,carbon,paint,{flapAngle:12,endplates:true});
    frontWing.position.set(0,0.07,-L*0.52); group.add(frontWing);
    // bico do nariz ligando asa ao corpo
    group.add(box(W*0.10,0.07,L*0.18,paint,0,H*0.30,-L*0.47,0.12));
    rearWing=new THREE.Group();
    const rwMain=wingGroup(spec.wingR,0.30,carbon,paint,{flapAngle:spec.wingRAngle,endplates:true});
    rwMain.position.set(0,H*0.92,L*0.50); rearWing.add(rwMain); rearFlap=rwMain.userData.flap;
    // pilar central + viga
    rearWing.add(box(0.05,H*0.42,0.10,carbon,0,H*0.66,L*0.47));
    rearWing.add(box(W*0.46,0.035,0.16,carbon,0,H*0.52,L*0.50));
    group.add(rearWing);
    // luz de chuva
    const rainMat=new THREE.MeshStandardMaterial({color:0x330000, emissive:0xff0000, emissiveIntensity:2});
    const rain=box(0.10,0.14,0.03,rainMat,0,H*0.62,L*0.515);
    group.add(rain); group.userData.rainMat=rainMat;
  } else if(isIndy){
    frontWing=wingGroup(spec.wingF,0.40,carbon,paint,{flapAngle:8,endplates:true});
    frontWing.position.set(0,0.09,-L*0.52); group.add(frontWing);
    group.add(box(W*0.12,0.08,L*0.20,paint,0,H*0.28,-L*0.46,0.10));
    rearWing=new THREE.Group();
    const rwMain=wingGroup(spec.wingR,0.34,carbon,paint,{flapAngle:spec.wingRAngle,endplates:true});
    rwMain.position.set(0,H*0.98,L*0.52); rearWing.add(rwMain); rearFlap=rwMain.userData.flap;
    rearWing.add(box(0.05,H*0.5,0.10,carbon,0,H*0.72,L*0.49));
    group.add(rearWing);
  } else if(isGT){
    // splitter dianteiro + canards
    frontWing=box(W*0.98,0.03,L*0.12,carbon,0,0.07,-L*0.52);
    group.add(frontWing);
    [-1,1].forEach(s=> group.add(box(0.22,0.02,0.30,carbon, s*(W*0.52),H*0.30,-L*0.42, 0,s*-0.35,s*0.2)));
    rearWing=new THREE.Group();
    const rwMain=wingGroup(spec.wingR,0.36,carbon,accent,{flapAngle:spec.wingRAngle,endplates:true});
    rwMain.position.set(0,H*1.12,L*0.50); rearWing.add(rwMain); rearFlap=rwMain.userData.flap;
    // pescoço de cisne (2 suportes curvos em caixas)
    [-1,1].forEach(s=>{
      rearWing.add(box(0.045,H*0.34,0.09,carbon, s*W*0.18,H*0.92,L*0.44,0.35));
    });
    group.add(rearWing);
    // caixas de roda traseiras pronunciadas
    [-1,1].forEach(s=> group.add(box(W*0.16,H*0.36,L*0.30,paint, s*W*0.44,H*0.38,L*0.08)));
  } else { // RUA
    frontWing=box(W*0.95,0.03,L*0.10,carbon,0,0.08,-L*0.52); group.add(frontWing);
    rearWing=new THREE.Group();
    const rwMain=wingGroup(spec.wingR,0.30,paint,accent,{flapAngle:spec.wingRAngle,endplates:false});
    rwMain.position.set(0,H*0.98,L*0.50); rearWing.add(rwMain); rearFlap=rwMain.userData.flap;
    [-1,1].forEach(s=> rearWing.add(box(0.04,H*0.20,0.08,carbon, s*W*0.20,H*0.86,L*0.46)));
    group.add(rearWing);
  }

  // --- rodas (posições à mão pela distância entre eixos) ---
  const wheelRadius = isF1?0.36 : isIndy?0.35 : 0.34;
  const wb=spec.wheelbase;
  const wheelPos={
    FL:{x:-(W/2 - spec.tireFront/2 + (isF1?0.03:0)), z:-wb/2, front:true, tire:spec.tireFront},
    FR:{x: (W/2 - spec.tireFront/2 + (isF1?0.03:0)), z:-wb/2, front:true, tire:spec.tireFront},
    RL:{x:-(W/2 - spec.tireRear/2 + (isF1?0.03:0)),  z: wb/2, front:false, tire:spec.tireRear},
    RR:{x: (W/2 - spec.tireRear/2 + (isF1?0.03:0)),  z: wb/2, front:false, tire:spec.tireRear},
  };
  const wheels={};
  Object.entries(wheelPos).forEach(([k,p])=>{
    const w=makeWheel(spec,p.tire,wheelRadius,mats);
    w.steer.position.set(p.x,wheelRadius,p.z);
    group.add(w.steer);
    wheels[k]=w;
  });

  // --- luzes (GT/RUA) ---
  if(isGT || spec.cat==='RUA'){
    const headMat=new THREE.MeshStandardMaterial({color:0x222222, emissive:0xfff2cc, emissiveIntensity:1.6});
    [-1,1].forEach(s=> group.add(box(W*0.20,0.07,0.03,headMat, s*W*0.30,H*0.52,-L*0.495)));
    const tailMat=new THREE.MeshStandardMaterial({color:0x220000, emissive:0xff2020, emissiveIntensity:1.4});
    group.add(box(W*0.78,0.06,0.03,tailMat,0,H*0.62,L*0.50));
    if(isGT) group.add(box(W*0.30,0.05,0.03,headMat,0,H*0.34,-L*0.505));
  }

  // --- faixa lateral + número ---
  [-1,1].forEach(s=>{
    const stripe=box(0.015,H*0.10,L*0.55,accent, s*(W*0.495), H*0.42, L*0.06);
    stripe.rotation.z=s*0.02; group.add(stripe);
  });
  const decal=numberDecal(spec.number||7, spec.accent);
  if(isF1||isIndy){
    [-1,1].forEach(s=>{
      const d=decal.clone();
      d.position.set(s*0.045, H*0.86, L*0.30); d.rotation.y=s*Math.PI/2; d.scale.setScalar(0.8);
      group.add(d);
    });
  } else {
    const d=decal; d.rotation.x=-Math.PI/2; d.position.set(0,H*1.03,L*0.05); d.scale.setScalar(1.15);
    group.add(d);
  }

  group.userData={wheels, frontWing, rearWing, rearFlap, paintMat:paint, accentMat:accent,
                  isMod:false, radius:wheelRadius};
  return group;
}
