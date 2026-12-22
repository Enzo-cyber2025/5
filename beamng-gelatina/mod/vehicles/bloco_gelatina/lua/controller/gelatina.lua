-- Bloco de Gelatina: controlador principal.
--
-- O bloco nao tem rodas. Este arquivo le os pedais e a direcao como em qualquer
-- carro e empurra os nos da base, como se houvesse pneus invisiveis embaixo dela:
-- a base segue o caminho e o resto da gelatina vem balancando atras.
--
-- Os valores de cada tamanho ficam na secao "gelatina" do .jbeam correspondente.

local M = {}

-- exigido pelo jogo em todo controlador principal
M.type = "main"
M.defaultOrder = 500
M.engineInfo = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, "manual", obj:getId(), 0, 0, 1, 0, 0, 0}
M.fireEngineTemperature = 0
M.throttle = 0
M.brake = 0
M.clutchRatio = 0
M.drivingAggression = 0
M.shiftingAggression = 0

local abs, min, max, sqrt = math.abs, math.min, math.max, math.sqrt

local GRAVIDADE = 9.81
local PASSOS_POR_CALCULO = 4 -- a fisica roda a 2000 Hz; as forcas da base sao refeitas a 500 Hz
local ATRITO_ANDANDO = 0.02 -- quem segura a base sao os pneus virtuais
local ATRITO_PARADO = 1
local ATRITO_TOMBADO = 0.3
local TEMPO_REPOR = 1.2 -- s

-- quanto cada piso segura em relacao ao asfalto seco
local ADERENCIA_PISO = {
  ASPHALT = 1, ASPHALT_WET = 0.8, ROCK = 0.9, COBBLESTONE = 0.9, RUMBLE_STRIP = 0.9, WOOD = 0.85, METAL = 0.75,
  DIRT = 0.75, DIRT_DUSTY = 0.72, GRAVEL = 0.68, SANDY_ROAD = 0.68, GRASS = 0.66, SAND = 0.6, MUD = 0.5,
  SNOW = 0.42, SLIPPERY = 0.25, ICE = 0.18
}
local aderenciaPorMaterial = {}

local cfg -- valores do tamanho escolhido
local massaTotal, meioLado = 1, 0.5
local xEixo = 0 -- "eixo traseiro": ponto que nao escorrega de lado nas curvas

-- todos os nos da gelatina
local nTodos, cidTodos, massaTodos, x0, y0, z0 = 0, {}, {}, {}, {}, {}
local relX, relY, relZ, forcaTodos = {}, {}, {}, {}
-- nos da base (os "pneus")
local nBase, idxBase, contatoBase, forcaBase, longBase, latBase = 0, {}, {}, {}, {}, {}
local noRef = 0
local acelCorpo, semGiro = vec3(), vec3() -- parte da aceleracao que vai para o corpo todo

-- comandos
local acelerador, freio, volante, freioDeMao = 0, 0, 0, 0
local sentido = 1 -- 1 = frente, -1 = re
local tempoParado = 0
local congelado = false

-- estado do bloco, atualizado a 100 Hz
local frenteX, frenteY, frenteZ = 0, -1, 0
local esqX, esqY, esqZ = 1, 0, 0
local cimaZ = 1
local velFrente = 0
local giroAlvo, acelMotor, acelFreio = 0, 0, 0
local somaContato, tocando = 0, false -- "tocando": qualquer no encostado em algo
local aderenciaPiso, aderenciaPisoAlvo = 1, 1
local estacionado = true
local atritoAtual

-- desvirar sozinho depois de capotar
local tempoCaido, tempoDesvirando = 0, 0
-- voltar a ser um cubo quando uma batida vira um pedaco do avesso
local nCelulas, celulas = 0, {}
local tempoAvesso, tempoRepondo, passosAteChecar = 0, 0, 0
-- no ar, ou quase tombando, o bloco e puxado de volta para ficar de pe
local tempoNoAr = 0
local forcarTodos = false -- alguma das tres coisas acima esta mexendo em todos os nos
local soltarBase = false -- os "pneus" ficam desligados enquanto o bloco se conserta ou desvira

local contadorPassos = 0

local function numero(valor, padrao)
  if type(valor) == "number" and valor == valor then
    return valor
  end
  return padrao
end

local function limitar(valor, minimo, maximo)
  return max(minimo, min(maximo, valor))
end

local function definirAtrito(coef)
  if atritoAtual == coef then
    return
  end
  atritoAtual = coef
  for i = 1, nBase do
    obj:setNodeFrictionSlidingCoefs(cidTodos[idxBase[i]], coef, coef)
  end
end

-- 500 Hz: forca de cada "pneu", a partir da velocidade do proprio no
local function calcularBase()
  acelCorpo:set(0, 0, 0)
  if somaContato < 0.05 or cimaZ < 0.5 or soltarBase then
    for i = 1, nBase do
      forcaBase[i]:set(0, 0, 0)
    end
    return
  end

  local limite = cfg.aderencia * aderenciaPiso * GRAVIDADE
  local somaLong, somaLat = 0, 0
  for i = 1, nBase do
    local n = idxBase[i]
    local vel = obj:getNodeVelocityVector(cidTodos[n])
    local vx, vy, vz = vel.x, vel.y, vel.z
    local vLong = vx * frenteX + vy * frenteY + vz * frenteZ
    local vLat = vx * esqX + vy * esqY + vz * esqZ
    local x = -y0[n] -- posicao do no para a frente do bloco

    -- de lado, o no so pode ir para onde o "pneu" aponta
    local aLat = (giroAlvo * (x - xEixo) - vLat) / cfg.respostaLateral
    local limiteNo, freioNo = limite, acelFreio
    if freioDeMao > 0.05 and x < 0 then -- freio de mao: so a metade de tras trava e desliza
      limiteNo = limite * (1 - 0.6 * freioDeMao)
      freioNo = max(freioNo, freioDeMao * limite)
    end
    local aLong = acelMotor - limitar(vLong / 0.06, -freioNo, freioNo)

    local total = sqrt(aLat * aLat + aLong * aLong)
    if total > limiteNo then
      local corte = limiteNo / total
      aLat, aLong = aLat * corte, aLong * corte
    end
    longBase[i], latBase[i] = aLong, aLat
    somaLong, somaLat = somaLong + aLong * contatoBase[i], somaLat + aLat * contatoBase[i]
  end

  -- parte do empurrao vai para o corpo inteiro: so pela base, o bloco tombaria ao acelerar
  local apoio = min(somaContato / (nBase * 0.35), 1)
  local corpoLong = cfg.corpo * somaLong / somaContato
  local corpoLat = cfg.corpo * somaLat / somaContato
  local segLong, segLat = corpoLong, corpoLat
  if estacionado then -- na ladeira o atrito segura a base; o corpo recebe ajuda para nao pender tanto
    segLong, segLat = segLong + cfg.corpo * GRAVIDADE * frenteZ, segLat + cfg.corpo * GRAVIDADE * esqZ
  end
  acelCorpo:set(
    (frenteX * segLong + esqX * segLat) * apoio,
    (frenteY * segLong + esqY * segLat) * apoio,
    (frenteZ * segLong + esqZ * segLat) * apoio
  )
  local massaPorContato = massaTotal * apoio / somaContato
  for i = 1, nBase do
    local m = massaPorContato * contatoBase[i]
    local aLong, aLat = (longBase[i] - corpoLong) * m, (latBase[i] - corpoLat) * m
    forcaBase[i]:set(frenteX * aLong + esqX * aLat, frenteY * aLong + esqY * aLat, frenteZ * aLong + esqZ * aLat)
  end
end

-- 2000 Hz: as forcas valem por um passo da fisica, entao sao reaplicadas em todos
local function update(dt)
  contadorPassos = contadorPassos + 1
  if contadorPassos >= PASSOS_POR_CALCULO then
    contadorPassos = 0
    calcularBase()
  end

  if forcarTodos then
    for i = 1, nTodos do
      obj:applyForceVector(cidTodos[i], forcaTodos[i])
    end
  end
  if not soltarBase and somaContato >= 0.05 then
    for i = 1, nBase do
      obj:applyForceVector(cidTodos[idxBase[i]], forcaBase[i])
    end
    obj:applyClusterLinearAngularAccel(noRef, acelCorpo, semGiro)
  end
end

-- gira o bloco inteiro com a aceleracao angular (tx, ty, tz) e o empurra para cima
local function girarTodos(cx, cy, cz, tx, ty, tz, subir)
  for i = 1, nTodos do
    local rx, ry, rz = relX[i] - cx, relY[i] - cy, relZ[i] - cz
    local m = massaTodos[i]
    forcaTodos[i]:set(m * (ty * rz - tz * ry), m * (tz * rx - tx * rz), m * (tx * ry - ty * rx + subir))
  end
end

-- procura celulas da grade viradas do avesso (volume negativo)
local function temAvesso()
  for c = 1, nCelulas do
    local q = celulas[c]
    local o, a, b, d = q[1], q[2], q[3], q[4]
    local ox, oy, oz = relX[o], relY[o], relZ[o]
    local ax, ay, az = relX[a] - ox, relY[a] - oy, relZ[a] - oz
    local bx, by, bz = relX[b] - ox, relY[b] - oy, relZ[b] - oz
    local dx, dy, dz = relX[d] - ox, relY[d] - oy, relZ[d] - oz
    if ((ay * bz - az * by) * dx + (az * bx - ax * bz) * dy + (ax * by - ay * bx) * dz) * q[5] < 0.02 then
      return true
    end
  end
  return false
end

-- 100 Hz: posicao do bloco, marcha, motor, freio e curva
local function updateFixedStep(dt)
  -- orientacao e movimento medios de todos os nos, para o balanco nao atrapalhar
  local cx, cy, cz, velX, velY, velZ, energia = 0, 0, 0, 0, 0, 0, 0
  local ux, uy, uz = 0, 0, 0
  local gx, gy, gz = 0, 0, 0
  local lx, ly, lz = 0, 0, 0
  for i = 1, nTodos do
    local p = obj:getNodePosition(cidTodos[i])
    local vel = obj:getNodeVelocityVector(cidTodos[i])
    local m, px, py, pz, vx, vy, vz = massaTodos[i], p.x, p.y, p.z, vel.x, vel.y, vel.z
    relX[i], relY[i], relZ[i] = px, py, pz
    cx, cy, cz = cx + m * px, cy + m * py, cz + m * pz
    velX, velY, velZ = velX + m * vx, velY + m * vy, velZ + m * vz
    energia = energia + m * (vx * vx + vy * vy + vz * vz)
    local mz = m * z0[i]
    ux, uy, uz = ux + mz * px, uy + mz * py, uz + mz * pz
    local my = m * y0[i]
    gx, gy, gz = gx + my * px, gy + my * py, gz + my * pz
    lx = lx + m * (py * vz - pz * vy)
    ly = ly + m * (pz * vx - px * vz)
    lz = lz + m * (px * vy - py * vx)
  end
  local inv = 1 / massaTotal
  cx, cy, cz, velX, velY, velZ = cx * inv, cy * inv, cz * inv, velX * inv, velY * inv, velZ * inv
  local normaU = sqrt(ux * ux + uy * uy + uz * uz) + 1e-9
  ux, uy, uz = ux / normaU, uy / normaU, uz / normaU
  cimaZ = uz
  -- velocidade de giro (o bloco e um cubo: inercia = m * lado^2 / 6)
  local invInercia = 6 / (massaTotal * 4 * meioLado * meioLado)
  local wx = (lx - massaTotal * (cy * velZ - cz * velY)) * invInercia
  local wy = (ly - massaTotal * (cz * velX - cx * velZ)) * invInercia
  local wz = (lz - massaTotal * (cx * velY - cy * velX)) * invInercia

  -- a base define para onde o bloco aponta e a inclinacao do chao
  local fx, fy, fz, ex, ey, ez = 0, 0, 0, 0, 0, 0
  for i = 1, nBase do
    local n = idxBase[i]
    local kx, ky = x0[n], -y0[n]
    fx, fy, fz = fx + relX[n] * ky, fy + relY[n] * ky, fz + relZ[n] * ky
    ex, ey, ez = ex + relX[n] * kx, ey + relY[n] * kx, ez + relZ[n] * kx
  end
  local normaF = sqrt(fx * fx + fy * fy + fz * fz) + 1e-9
  fx, fy, fz = fx / normaF, fy / normaF, fz / normaF
  local proj = ex * fx + ey * fy + ez * fz
  ex, ey, ez = ex - proj * fx, ey - proj * fy, ez - proj * fz
  local normaE = sqrt(ex * ex + ey * ey + ez * ez) + 1e-9
  frenteX, frenteY, frenteZ = fx, fy, fz
  esqX, esqY, esqZ = ex / normaE, ey / normaE, ez / normaE

  velFrente = velX * fx + velY * fy + velZ * fz
  aderenciaPiso = aderenciaPiso + (aderenciaPisoAlvo - aderenciaPiso) * min(dt * 8, 1)

  -- marcha como no cambio automatico "arcade" do jogo: parado, o acelerador engata a
  -- frente e o freio engata a re; andando, o pedal contrario freia
  if sentido > 0 and freio > 0.1 and acelerador < 0.1 and velFrente < 0.4 then
    tempoParado = tempoParado + dt
    if tempoParado > 0.15 then
      sentido, tempoParado = -1, 0
    end
  elseif sentido < 0 and acelerador > 0.1 and freio < 0.1 and velFrente > -0.4 then
    tempoParado = tempoParado + dt
    if tempoParado > 0.15 then
      sentido, tempoParado = 1, 0
    end
  else
    tempoParado = 0
  end
  local pedalMotor = sentido > 0 and acelerador or freio
  local pedalFreio = sentido > 0 and freio or acelerador
  if congelado then
    pedalMotor, pedalFreio = 0, 1
  end
  M.throttle, M.brake = pedalMotor, pedalFreio

  local rapidez = abs(velFrente)
  local velMax = sentido > 0 and cfg.velMax or cfg.velRe
  local velNoSentido = velFrente * sentido
  local folga = limitar((velMax - velNoSentido) / (0.06 * velMax), 0, 1)
  local subida = max(GRAVIDADE * fz * sentido, 0)
  acelMotor = pedalMotor * min(cfg.acel + 0.7 * subida, cfg.potencia / max(velNoSentido, 0.5)) * folga * sentido
  acelFreio = pedalFreio * cfg.freio
  local voltando = velNoSentido < -0.3 -- rolando ao contrario da marcha, como ao descer de re uma ladeira
  if pedalMotor < 0.02 then
    -- sem pedal, o bloco perde velocidade como um carro engatado e, quase parado, segura sozinho
    acelFreio = max(acelFreio, cfg.freioMotor + (voltando and subida or 0), cfg.freio * limitar(1.5 - rapidez, 0, 1))
  elseif voltando then
    acelFreio = max(acelFreio, pedalMotor * cfg.freio)
  end

  -- curva: em baixa vale o raio minimo, em alta vale a aderencia
  local curva = min(1 / cfg.raioMin, cfg.aderencia * aderenciaPiso * GRAVIDADE * 0.95 / max(rapidez * rapidez, 0.01))
  giroAlvo = -volante * curva * velFrente

  local quieto = pedalMotor < 0.02 and velX * velX + velY * velY + velZ * velZ < 0.2
  if estacionado then
    estacionado = pedalMotor < 0.02 and rapidez < 0.6
  else
    estacionado = quieto and (abs(wx) + abs(wy) + abs(wz)) < 1
  end
  definirAtrito(estacionado and ATRITO_PARADO or cimaZ < 0.5 and ATRITO_TOMBADO or ATRITO_ANDANDO)

  -- so conserta depois que a batida acabou: no meio dela, isso faria o bloco quicar
  passosAteChecar = passosAteChecar - 1
  if passosAteChecar <= 0 then
    passosAteChecar = 5
    if not temAvesso() then
      tempoAvesso, tempoRepondo = 0, 0
    elseif tempoRepondo <= 0 then
      tempoAvesso = tempoAvesso + 5 * dt * (energia * inv < 0.5 * meioLado and 3 or 1)
      if tempoAvesso > max(0.7 * sqrt(2 * meioLado), 0.4) then
        tempoAvesso, tempoRepondo, tempoDesvirando = 0, TEMPO_REPOR, 0
      end
    end
  end
  soltarBase = tempoRepondo > 0 or tempoDesvirando > 0
  forcarTodos = tempoRepondo > 0
  if tempoRepondo > 0 then
    -- cada no e puxado para o seu lugar no cubo que melhor encaixa na posicao atual
    tempoRepondo = tempoRepondo - dt
    local prj = gx * ux + gy * uy + gz * uz
    gx, gy, gz = gx - prj * ux, gy - prj * uy, gz - prj * uz
    local normaG = sqrt(gx * gx + gy * gy + gz * gz) + 1e-9
    gx, gy, gz = gx / normaG, gy / normaG, gz / normaG
    local hx, hy, hz = gy * uz - gz * uy, gz * ux - gx * uz, gx * uy - gy * ux
    local puxar, amortecer = cfg.repor * cfg.repor * min((TEMPO_REPOR - tempoRepondo) / 0.4, 1), 2 * cfg.repor
    for i = 1, nTodos do
      local m, a, b, c = massaTodos[i], x0[i], y0[i], z0[i]
      local vel = obj:getNodeVelocityVector(cidTodos[i])
      forcaTodos[i]:set(
        m * (puxar * (cx + hx * a + gx * b + ux * c - relX[i]) - amortecer * (vel.x - velX)),
        m * (puxar * (cy + hy * a + gy * b + uy * c - relY[i]) - amortecer * (vel.y - velY)),
        m * (puxar * (cz + hz * a + gz * b + uz * c - relZ[i]) - amortecer * (vel.z - velZ))
      )
    end
    return
  end

  -- capotou e parou: da um pulinho e cai de pe
  if tempoDesvirando > 0 then
    tempoDesvirando = tempoDesvirando - dt
    if cimaZ > 0.93 then
      tempoDesvirando = 0
    end
  elseif cimaZ < 0.5 and tocando and not congelado and tempoAvesso == 0 and wx * wx + wy * wy + wz * wz < 6 / meioLado and velX * velX + velY * velY + velZ * velZ < 30 * meioLado then
    tempoCaido = tempoCaido + dt
    if tempoCaido > 0.5 then
      tempoCaido = 0
      tempoDesvirando = 1.6 * sqrt(meioLado * 2)
    end
  else
    tempoCaido = 0
  end
  tempoNoAr = tocando and 0 or tempoNoAr + dt

  -- quanto ajudar a ficar de pe: tudo no ar; no chao, so acima de uns 11 graus de inclinacao,
  -- para nao tirar o balanco normal da gelatina
  local angulo = math.acos(limitar(uz, -1, 1))
  local ajuda = tempoNoAr > 0.1 and 1 or limitar((angulo - 0.2) / 0.2, 0, 1)
  if congelado or estacionado then
    ajuda = 0
  end
  if tempoDesvirando <= 0 and ajuda <= 0 then
    return
  end

  forcarTodos = true
  -- eixo = cima do bloco x vertical do mundo; de cabeca para baixo, gira para o lado
  local ax, ay = uy, -ux
  local seno = sqrt(ax * ax + ay * ay)
  if uz < 0 and seno < 0.05 then
    ax, ay, seno = fx, fy, sqrt(fx * fx + fy * fy)
  end
  seno = max(seno, 1e-6)
  local ganho = GRAVIDADE / (2 * meioLado)
  if tempoDesvirando > 0 then
    local puxao = min(angulo * 2.6, 3) * ganho / seno
    local amortecer = 1.5 * sqrt(ganho)
    local subir = tocando and GRAVIDADE * 0.95 or GRAVIDADE * 0.35
    girarTodos(cx, cy, cz, ax * puxao - wx * amortecer, ay * puxao - wy * amortecer, -wz * amortecer, subir)
  else
    -- a forca e limitada: um salto se endireita, uma capotagem violenta ainda roda bastante
    local puxao, amortecer = angulo * ganho / seno, 2 * sqrt(ganho)
    local tx, ty = ax * puxao - wx * amortecer, ay * puxao - wy * amortecer
    local corte = ajuda * min(cfg.equilibrio * ganho / (sqrt(tx * tx + ty * ty) + 1e-9), 1)
    girarTodos(cx, cy, cz, tx * corte, ty * corte, 0, 0)
  end
end

-- o jogo avisa cada no que encosta em algo: serve para saber em que piso o bloco esta
local function nodeCollision(p)
  local aderencia = aderenciaPorMaterial[p.materialID2] or aderenciaPorMaterial[p.materialID1]
  if aderencia then
    aderenciaPisoAlvo = aderencia
  end
end

local function updateGFX(dt)
  acelerador = limitar(numero(electrics.values.throttle_input, 0), 0, 1)
  freio = limitar(numero(electrics.values.brake_input, 0), 0, 1)
  volante = limitar(numero(electrics.values.steering_input, 0), -1, 1)
  freioDeMao = limitar(numero(electrics.values.parkingbrake_input, 0), 0, 1)

  -- quais nos da base tocam o chao, suavizado porque o contato pisca de um quadro para outro
  local mistura = min(dt * 20, 1)
  local soma = 0
  tocando = false
  for i = 1, nBase do
    local toca = obj:isNodeColliding(cidTodos[idxBase[i]])
    tocando = tocando or toca
    contatoBase[i] = contatoBase[i] + ((toca and 1 or 0) - contatoBase[i]) * mistura
    soma = soma + contatoBase[i]
  end
  somaContato = soma
  if not tocando then
    for i = 1, nTodos do
      if obj:isNodeColliding(cidTodos[i]) then
        tocando = true
        break
      end
    end
  end

  local marcha, indice = "N", 0
  if not estacionado or M.throttle > 0.02 then
    marcha, indice = sentido > 0 and "D" or "R", sentido
  end
  local valores = electrics.values
  valores.throttle = M.throttle
  valores.brake = M.brake
  valores.clutch = 0
  valores.clutchRatio = 1
  valores.gear = marcha
  valores.gearIndex = indice
  valores.rpm = 0
  valores.oiltemp = 0
  valores.watertemp = 0
  valores.fuel = 1
  valores.lowfuel = false
  valores.checkengine = false
  valores.ignition = true
  valores.engineThrottle = M.throttle
  valores.running = true
  valores.wheelspeed = abs(velFrente) -- velocimetro e filtros da direcao
  valores.gearboxMode = "none"
  valores.freezeState = congelado

  if streams.willSend("engineInfo") then
    M.engineInfo[6] = marcha
    M.engineInfo[11] = obj:getGroundSpeed()
    M.engineInfo[17] = indice
  end
end

local function reset()
  acelerador, freio, volante, freioDeMao = 0, 0, 0, 0
  sentido, tempoParado = 1, 0
  congelado, estacionado = false, true
  velFrente, giroAlvo, acelMotor, acelFreio = 0, 0, 0, 0
  frenteX, frenteY, frenteZ, esqX, esqY, esqZ, cimaZ = 0, -1, 0, 1, 0, 0, 1
  somaContato, tocando = 0, false
  aderenciaPiso, aderenciaPisoAlvo = 1, 1
  tempoCaido, tempoDesvirando, contadorPassos = 0, 0, 0
  tempoAvesso, tempoRepondo, passosAteChecar = 0, 0, 0
  tempoNoAr, forcarTodos, soltarBase = 0, false, false
  M.throttle, M.brake = 0, 0
  atritoAtual = nil -- a fisica volta ao atrito do .jbeam
  for i = 1, nBase do
    contatoBase[i] = 0
    forcaBase[i]:set(0, 0, 0)
  end
end

local function init(dados)
  cfg = {
    velMax = numero(dados.velMax, 50), -- m/s
    velRe = numero(dados.velRe, 12), -- m/s
    acel = numero(dados.acel, 5), -- m/s^2
    potencia = numero(dados.potencia, 100), -- W por kg
    freio = numero(dados.freio, 8), -- m/s^2
    freioMotor = numero(dados.freioMotor, 0.8), -- m/s^2
    aderencia = numero(dados.aderencia, 0.8), -- fracao da gravidade
    raioMin = numero(dados.raioMin, 4), -- m
    respostaLateral = numero(dados.respostaLateral, 0.06), -- s
    corpo = numero(dados.corpo, 0.5), -- 0 = empurra so a base (balanca mais), 1 = o bloco todo
    repor = numero(dados.repor, 90), -- 1/s, rapidez com que um pedaco do avesso volta ao lugar
    equilibrio = numero(dados.equilibrio, 1.2) -- 0 = sem ajuda para ficar de pe
  }

  -- os nos da gelatina levam a tag "gelatina"; os das cameras ficam de fora
  local minX, maxX, minY, maxY, minZ, maxZ = math.huge, -math.huge, math.huge, -math.huge, math.huge, -math.huge
  nTodos, nBase, massaTotal = 0, 0, 0
  local porIndice, ultimo = {}, 0
  for _, no in pairs(v.data.nodes) do
    if no.tag == "gelatina" then
      nTodos = nTodos + 1
      -- o nome do no termina com a posicao dele na grade: m302 = coluna 3, fila 0, andar 2
      local indice = tonumber(no.name:sub(-3))
      porIndice[indice] = nTodos
      ultimo = max(ultimo, indice % 10)
      cidTodos[nTodos] = no.cid
      massaTodos[nTodos] = no.nodeWeight
      x0[nTodos], y0[nTodos], z0[nTodos] = no.pos.x, no.pos.y, no.pos.z
      forcaTodos[nTodos] = vec3()
      massaTotal = massaTotal + no.nodeWeight
      minX, maxX = min(minX, no.pos.x), max(maxX, no.pos.x)
      minY, maxY = min(minY, no.pos.y), max(maxY, no.pos.y)
      minZ, maxZ = min(minZ, no.pos.z), max(maxZ, no.pos.z)
    end
  end
  noRef = v.data.refNodes[0].ref
  meioLado = (maxZ - minZ) * 0.5
  xEixo = -0.5 * meioLado
  for i = 1, nTodos do
    if z0[i] - minZ < meioLado * 0.02 then
      nBase = nBase + 1
      idxBase[nBase] = i
      contatoBase[nBase] = 0
      forcaBase[nBase] = vec3()
    end
    x0[i] = x0[i] - (minX + maxX) * 0.5
    y0[i] = y0[i] - (minY + maxY) * 0.5
    z0[i] = z0[i] - (minZ + maxZ) * 0.5
  end

  -- cada celula da grade e conferida pelos seus 8 cantos
  nCelulas = 0
  local volume = (2 * meioLado / ultimo) ^ 3
  for i = 0, ultimo - 1 do
    for j = 0, ultimo - 1 do
      for k = 0, ultimo - 1 do
        for canto = 0, 7 do
          local di, dj, dk = canto % 2, math.floor(canto / 2) % 2, math.floor(canto / 4)
          local si, sj, sk = 1 - 2 * di, 1 - 2 * dj, 1 - 2 * dk -- para que lado ficam os vizinhos
          local o = (i + di) * 100 + (j + dj) * 10 + k + dk
          nCelulas = nCelulas + 1
          celulas[nCelulas] = {
            porIndice[o], porIndice[o + 100 * si], porIndice[o + 10 * sj], porIndice[o + sk], si * sj * sk / volume
          }
        end
      end
    end
  end

  for id, material in pairs(particles.getMaterialsParticlesTable()) do
    aderenciaPorMaterial[id] = ADERENCIA_PISO[material.name]
  end

  mapmgr.enableTracking() -- para o transito enxergar o bloco
  obj:setSleepingEnabled(false)
  reset()
end

local function setFreeze(modo)
  congelado = modo == 1
end

M.init = init
M.reset = reset
M.update = update
M.updateFixedStep = updateFixedStep
M.updateGFX = updateGFX
M.nodeCollision = nodeCollision

M.setAggressionOverride = nop
M.setDefaultForwardMode = nop
M.shiftUp = nop
M.shiftDown = nop
M.shiftToGearIndex = nop
M.cycleGearboxModes = nop
M.setGearboxMode = nop
M.setStarter = nop
M.setEngineIgnition = nop
M.setFreeze = setFreeze
M.sendTorqueData = nop
M.vehicleActivated = nop

return M
