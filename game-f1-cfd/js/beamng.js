// =====================================================================
// BeamNG-style: carro como rede de NÓS e VIGAS (soft-body).
// Cada nó tem posição base (do perfil à mão), deslocamento permanente
// (deformação plástica) e elástico (mola que vibra e volta). Vigas são
// molas entre nós vizinhos — o overlay mostra a rede em tempo real.
// =====================================================================
import * as THREE from 'three';

export class BeamNGModel {
  constructor(nodesLocal, parent){
    this.nodes = nodesLocal.map(n=>({
      base: n.p.clone(), si:n.si, xi:n.xi,
      perm: new THREE.Vector3(), disp: new THREE.Vector3(), vel: new THREE.Vector3()
    }));
    this.parent=parent;
    // vigas: longitudinais (mesma coluna xi, seções vizinhas) + laterais (mesma seção)
    this.beams=[];
    const key=(si,xi)=>this.nodes.findIndex(n=>n.si===si && n.xi===xi);
    nodesLocal.forEach((n,idx)=>{
      const right=key(n.si,n.xi+1); if(right>=0) this.beams.push([idx,right]);
      const rear=key(n.si+1,n.xi); if(rear>=0) this.beams.push([idx,rear]);
    });
    // overlay: linhas das vigas + esferas nos nós
    this.group=new THREE.Group();
    const linePos=new Float32Array(this.beams.length*2*3);
    this.lineGeo=new THREE.BufferGeometry();
    this.lineGeo.setAttribute('position', new THREE.BufferAttribute(linePos,3));
    this.lines=new THREE.LineSegments(this.lineGeo,
      new THREE.LineBasicMaterial({color:0x00e5ff, transparent:true, opacity:0.85}));
    this.group.add(this.lines);
    const sphGeo=new THREE.SphereGeometry(0.045,8,8);
    this.nodeMeshes=this.nodes.map(()=>{
      const m=new THREE.Mesh(sphGeo,new THREE.MeshBasicMaterial({color:0xffd400}));
      this.group.add(m); return m;
    });
    this.group.visible=false;
    parent.add(this.group);
    this.damageEvents=0; this.maxStress=0;
    this.syncPositions();
  }
  setVisible(v){ this.group.visible=v; }
  applyImpact(localPoint, dirInward, strength, radius=1.4){
    // strength 0..1 (energia normalizada do impacto)
    let touched=0;
    this.nodes.forEach(n=>{
      const p=n.base.clone().add(n.perm).add(n.disp);
      const d=p.distanceTo(localPoint);
      const fall=Math.max(0, 1-d/radius);
      if(fall<=0) return;
      touched++;
      const amt=strength*fall;
      n.vel.addScaledVector(dirInward, amt*6.0);        // impulso elástico
      n.perm.addScaledVector(dirInward, amt*0.16);      // deformação permanente
    });
    if(touched && strength>0.15) this.damageEvents++;
    this.syncPositions();
  }
  update(dt){
    // mola-amortecedor de cada nó rumo à posição permanente (com overshoot)
    this.nodes.forEach(n=>{
      const k=140, c=11;
      const f=n.disp.clone().multiplyScalar(-k).addScaledVector(n.vel,-c);
      // disp definido relativo à permanente: aceleração = -k*disp - c*vel
      n.vel.addScaledVector(f,dt);
      n.disp.addScaledVector(n.vel,dt);
      n.disp.multiplyScalar(Math.max(0,1-0.6*dt));
    });
    this.syncPositions();
  }
  syncPositions(){
    const arr=this.lineGeo.attributes.position.array;
    const pos=this.nodes.map(n=> n.base.clone().add(n.perm).add(n.disp));
    this.beams.forEach(([a,b],bi)=>{
      arr[bi*6]=pos[a].x; arr[bi*6+1]=pos[a].y; arr[bi*6+2]=pos[a].z;
      arr[bi*6+3]=pos[b].x; arr[bi*6+4]=pos[b].y; arr[bi*6+5]=pos[b].z;
    });
    this.lineGeo.attributes.position.needsUpdate=true;
    let maxStress=0;
    this.nodes.forEach((n,i)=>{
      const p=pos[i];
      this.nodeMeshes[i].position.copy(p);
      const stress=n.perm.length()*2.2 + n.disp.length()*1.5;
      maxStress=Math.max(maxStress,stress);
      const col=new THREE.Color().setHSL(Math.max(0, 0.16-stress*0.16), 1.0, 0.5);
      this.nodeMeshes[i].material.color.copy(col);
    });
    this.maxStress=maxStress;
  }
  damage01(){
    if(!this.nodes.length) return 0;
    let s=0; this.nodes.forEach(n=> s+=n.perm.length());
    return Math.min(1, s/this.nodes.length*6 + this.damageEvents*0.02);
  }
  // deformação média por região (frente/meio/trás) para efeitos no carro
  regionDamage(){
    const bySi={};
    this.nodes.forEach(n=>{ (bySi[n.si]=bySi[n.si]||[]).push(n.perm.length()); });
    const keys=Object.keys(bySi).map(Number).sort((a,b)=>a-b);
    const avg=arr=>arr.reduce((a,b)=>a+b,0)/Math.max(1,arr.length);
    const first=keys.slice(0,2).flatMap(k=>bySi[k]);
    const mid=keys.slice(2,-2).flatMap(k=>bySi[k]);
    const last=keys.slice(-2).flatMap(k=>bySi[k]);
    return {front:avg(first), mid:avg(mid), rear:avg(last)};
  }
  reset(){
    this.nodes.forEach(n=>{ n.perm.set(0,0,0); n.disp.set(0,0,0); n.vel.set(0,0,0); });
    this.damageEvents=0; this.syncPositions();
  }
}
