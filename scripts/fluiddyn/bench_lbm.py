#!/usr/bin/env python3
"""Quick Python port of the FluidDyn LBM kernel for benchmarking and validation."""
import math, time
import numpy as np

cx = [0,1,-1,0,0,0,0,1,-1,1,-1,1,-1,1,-1]
cy = [0,0,0,1,-1,0,0,1,1,-1,-1,0,0,0,0]
cz = [0,0,0,0,0,1,-1,0,0,0,0,1,1,-1,-1]
w  = [2/9,1/9,1/9,1/9,1/9,1/9,1/9,1/36,1/36,1/36,1/36,1/36,1/36,1/36,1/36]
opp = [0,2,1,4,3,6,5,9,8,7,11,10,13,12,14]

def feq(i, rho, u, v, wv):
    cu = cx[i]*u + cy[i]*v + cz[i]*wv
    return w[i]*rho*(1 + 3*cu + 4.5*cu*cu - 1.5*(u*u+v*v+wv*wv))

def run(nx=18, ny=10, nz=10, u=0.05, tau=0.8, iters=60, solid_cells=None, box=False):
    n = nx*ny*nz
    f = np.zeros((15, n))
    for i in range(15):
        f[i, :] = w[i]
    omega = 1/tau
    solid = np.zeros(n, dtype=bool)
    if box:
        x0,x1 = 4,8
        y0,y1 = 2,ny-2
        z0,z1 = 2,nz-2
        for z in range(z0,z1+1):
            for y in range(y0,y1+1):
                for x in range(x0,x1+1):
                    ci = (z-1)*nx*ny + (y-1)*nx + x
                    solid[ci] = True
    for it in range(iters):
        f2 = f.copy()
        # collision + streaming
        for ci in range(n):
            if solid[ci]:
                continue
            x = ci % nx + 1
            y = (ci // nx) % ny + 1
            z = ci // (nx*ny) + 1
            for i in range(15):
                nx2 = x + cx[i]; ny2 = y + cy[i]; nz2 = z + cz[i]
                if 1 <= nx2 <= nx and 1 <= ny2 <= ny and 1 <= nz2 <= nz:
                    ni = (nz2-1)*nx*ny + (ny2-1)*nx + nx2 - 1
                    if not solid[ni]:
                        f2[i, ni] = f[i, ci]
                    else:
                        f2[opp[i], ci] = f[i, ci]
                else:
                    if nx2 < 1:
                        f2[opp[i], ci] = f[i, ci]
                    elif nx2 > nx:
                        f2[i, ci] = f[i, ci]
                    else:
                        f2[opp[i], ci] = f[i, ci]
        f = f2
        # inlet / outlet
        for y in range(1, ny+1):
            for z in range(1, nz+1):
                ci = (z-1)*nx*ny + (y-1)*nx + 0
                if not solid[ci]:
                    for i in range(15):
                        f[i, ci] = feq(i, 1.0, u, 0, 0)
                co = (z-1)*nx*ny + (y-1)*nx + nx-1
                if not solid[co]:
                    cn = co - 1
                    for i in range(15):
                        f[i, co] = f[i, cn]
    return f

if __name__ == "__main__":
    t0 = time.time()
    f = run()
    dt = time.time()-t0
    print(f"empty 18x10x10 60 iters: {dt:.3f}s")
    t0 = time.time()
    f = run(box=True)
    dt = time.time()-t0
    print(f"box 18x10x10 60 iters: {dt:.3f}s")
    # Estimate Lua time: LuaJIT often ~0.5-2x Python for simple loops, but this port is naive
    print(f"Estimated Lua per case (0.3x Python): {dt*0.3:.1f}s")
