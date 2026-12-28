// =====================================================================
// CFD em tempo real (substituto jogável do OpenFOAM/CFDOF offline):
//  - mapa aero por carro (Cd/Cl) interpolado do mapa do CFDOF (data.js)
//  - esteira: arrasto + downforce calculados a cada passo de física
//  - partículas de ar advectadas ao redor do corpo (perfil à mão),
//    com vórtices de asa traseira e turbulência de esteira atrás do carro
// O caso OpenFOAM/FreeCAD completo está em cfd-opencfd/ e blender/.
// =====================================================================
import * as THREE from 'three';
import { aeroFromMap } from './data.js';

const RHO = 1.225;

export function computeAero(spec, speedMs, opts={}){
  const v=Math.abs(speedMs);
  const aoa = spec.wingRAngle + (opts.wingAdj||0);
  const map = aeroFromMap(spec.cat, aoa, spec);
  let {cd, clf, clr} = map;
  if(opts.drs){ cd*=0.62; clr*=0.55; }
  if(opts.pushToPass){ /* Indy: só potência, sem mudança aero */ }
  const areaFactor = spec.cat==='F1'?0.80 : spec.cat==='GT'?0.84 : 0.82;
  const A = spec.width*spec.height*areaFactor;
  const q = 0.5*RHO*v*v;
  const yawFactor = 1 + Math.min(0.6, Math.abs(opts.yawRate||0)*0.25 + Math.abs(opts.slip||0)*0.8);
  const wakeDown = opts.wakeFactor ?? 1; // 0.5..1 (ar sujo atrás de rival)
  const dmg = opts.damage||0;
  const cdEff = cd*yawFactor*(1+dmg*0.35);
  const dragN = q*cdEff*A;
  const downF = q*clf*A*wakeDown*(1-Math.min(0.3,dmg*0.3));
  const downR = q*clr*A*wakeDown*(1-Math.min(0.45,dmg*0.5));
  return {dragN, downF, downR, cdEff, clf, clr, q, A, aoa, wakeDown};
}

export class CFDParticles {
  constructor(parent, spec, count=900){
    this.spec=spec; this.count=count;
    this.group=new THREE.Group();
    this.pos=new Float32Array(count*3);
    this.col=new Float32Array(count*3);
    this.seed=[];
    for(let i=0;i<count;i++){
      this.seed.push({
        x:(Math.random()-0.5)*spec.width*3.2,
        y:0.15+Math.random()*2.6,
        z:-20+Math.random()*44,
        side: Math.random()<0.5?-1:1
      });
    }
    this.geo=new THREE.BufferGeometry();
    this.geo.setAttribute('position', new THREE.BufferAttribute(this.pos,3));
    this.geo.setAttribute('color', new THREE.BufferAttribute(this.col,3));
    this.pts=new THREE.Points(this.geo, new THREE.PointsMaterial({
      size:0.10, vertexColors:true, transparent:true, opacity:0.9, sizeAttenuation:true, depthWrite:false
    }));
    this.group.add(this.pts);
    parent.add(this.group);
    this.group.visible=true;
  }
  setSpec(spec){ this.spec=spec; }
  halfWidthAt(z){
    const prof=this.spec.profile, L=this.spec.length;
    const zf=THREE.MathUtils.clamp(z/L,-0.5,0.5);
    for(let i=0;i<prof.length-1;i++){
      const a=prof[i], b=prof[i+1];
      if(zf>=a[0] && zf<=b[0]){
        const t=(zf-a[0])/Math.max(1e-6,(b[0]-a[0]));
        return (a[1]*(1-t)+b[1]*t)*this.spec.width;
      }
    }
    return this.spec.width*0.3;
  }
  topAt(z){
    const prof=this.spec.profile, L=this.spec.length;
    const zf=THREE.MathUtils.clamp(z/L,-0.5,0.5);
    for(let i=0;i<prof.length-1;i++){
      const a=prof[i], b=prof[i+1];
      if(zf>=a[0] && zf<=b[0]){
        const t=(zf-a[0])/Math.max(1e-6,(b[0]-a[0]));
        return (a[2]*(1-t)+b[2]*t)*this.spec.height;
      }
    }
    return this.spec.height*0.6;
  }
  update(dt, speedMs){
    if(!this.group.visible) return;
    const spec=this.spec, L=spec.length;
    const v=Math.max(2, Math.abs(speedMs));
    const flow = v*dt; // metros que o ar "anda" para trás neste frame (relativo ao carro)
    const pos=this.pos, col=this.col;
    const colFast=[0.55,0.85,1.0], colSuction=[0.75,0.45,1.0], colSlow=[1.0,0.38,0.25];
    for(let i=0;i<this.count;i++){
      const p=this.seed[i];
      p.z += flow;
      let x=p.x, y=p.y;
      // deflexão ao redor do corpo
      if(p.z>-L*0.62 && p.z<L*0.58){
        const hw=this.halfWidthAt(p.z)+0.35;
        const top=this.topAt(p.z)+0.25;
        if(Math.abs(x)<hw && y<top+0.35){
          if(Math.abs(x)>hw*0.45){ x = Math.sign(x||p.side)*(hw + (hw-Math.abs(x))*0.15); }
          else { y = top + 0.18 + (top-y)*0.25; }
        }
        // aceleração sobre o topo (sucção) -> cor roxa
        if(y>top-0.25 && y<top+0.55 && Math.abs(x)<hw) p.hot=1; else p.hot*=0.9;
      }
      // esteira + vórtices da asa traseira
      if(p.z>=L*0.5){
        const zt=(p.z-L*0.5);
        const cx=spec.wingR*0.46, cy=spec.height*1.0;
        [-cx,cx].forEach((vx,vi)=>{
          const dx=x-vx, dy=y-cy;
          const d2=dx*dx+dy*dy;
          if(d2<1.4){
            const rot=dt*3.2*Math.exp(-d2*1.4)*Math.min(1,v/40);
            const nx=vx+dx*Math.cos(rot)-dy*Math.sin(rot);
            const ny=cy+dx*Math.sin(rot)+dy*Math.cos(rot);
            x=nx; y=ny;
          }
        });
        y -= Math.min(0.5, zt*0.05) * (spec.cat==='F1'?1:0.6); // downwash
        p.hot = Math.max(p.hot||0, 0.55); // esteira = ar lento (vermelho)
      }
      if(p.z>26 || y<0.04){
        p.z=-20-Math.random()*3;
        p.x=(Math.random()-0.5)*spec.width*3.2;
        p.y=0.15+Math.random()*2.6;
        p.hot=0;
        x=p.x; y=p.y;
      }
      p.x=x; p.y=Math.max(0.05,y);
      pos[i*3]=p.x; pos[i*3+1]=p.y; pos[i*3+2]=p.z;
      const hot=p.hot||0;
      let r,gcol,b;
      if(hot>0.75){ [r,gcol,b]=colSuction; }
      else if(hot>0.4){ [r,gcol,b]=colSlow; }
      else { [r,gcol,b]=colFast; }
      const fade = p.z>20? Math.max(0,1-(p.z-20)/6):1;
      col[i*3]=r*fade; col[i*3+1]=gcol*fade; col[i*3+2]=b*fade;
    }
    this.geo.attributes.position.needsUpdate=true;
    this.geo.attributes.color.needsUpdate=true;
  }
}
