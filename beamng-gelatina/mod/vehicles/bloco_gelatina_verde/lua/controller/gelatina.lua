-- Bloco de Gelatina: ajuda o bloco a voltar a ser um cubo. Nao le pedais nem direcao
-- e nao leva o bloco a lugar nenhum: tudo aqui e forca de um pedaco do bloco no outro.
--
-- As barras do .jbeam ja fazem o bloco balancar, amassar e voltar. Depois de uma batida
-- muito forte sobram duas formas erradas em que elas ficam quietas, com o comprimento certo:
--
--   1. Do avesso: um lado atravessa o outro e o bloco vira uma copia espelhada de si mesmo.
--      Como ele e simetrico, basta cada no trocar de lugar com o do lado oposto. O contorno
--      do bloco fica onde estava.
--   2. Dobrado ou chapado: um pedaco deitou por cima do outro, ou o bloco ficou fino como
--      papel. Cada no e puxado para o lugar dele num cubo inteiro, ate as barras voltarem
--      a trabalhar. So com o bloco quieto: girando no ar ele estica sozinho e volta sozinho.

local M = {}

M.type = "auxiliary"

-- volume do bloco ou de uma celula da grade: 1 = normal, 0 = chapado, -1 = do avesso
local VOLUME_AVESSO = -0.6
local VOLUME_PRESO = 0.1
local VOLUME_SOLTO = 0.3

local ESPERA_TROCA = 0.1 -- s entre uma troca de lados e outra
local MAXIMO_TROCAS = 4 -- seguidas; se nao adiantou, para de trocar em vez de sacudir o bloco
local INTERVALO = 0.1 -- s entre uma olhada nas celulas e outra
-- estes dois valem para um bloco de 1 m; o maior balanca mais devagar e espera mais
local ESPERA_PUXAO = 0.9 -- s preso antes de puxar
local QUIETO = 1 -- m/s de um pedaco do bloco em relacao ao outro
local ESPERA_MAXIMA = 6 -- s; a espera dobra a cada puxao que nao resolveu
local PUXAO_MINIMO, PUXAO_MAXIMO = 40, 200 -- aceleracao do no mais longe do lugar, m/s^2
local SUBIDA = 1 -- s ate o puxao maximo
local DESISTE = 3 -- s puxando sem resolver: tem peso em cima; solta e espera mais
local PASSOS = 8 -- a fisica roda a 2000 Hz; o puxao e refeito a cada 8 passos (4 ms)

local todos, cantos, celulas = {}, {}, {}
local volumeCelula = 1
local esperaInicial, quieto = ESPERA_PUXAO, QUIETO

local eixoX, eixoY, eixoZ = vec3(), vec3(), vec3() -- arestas do bloco como estao agora
local cuboX, cuboY, cuboZ = vec3(), vec3(), vec3() -- arestas do cubo inteiro mais parecido
local centro = vec3()
local desdeTroca, desdeOlhada, tempoPreso, tempoPuxando = 0, 0, 0, 0
local trocas, espera = 0, esperaInicial
local acertarVelocidade, puxando = false, false
local passo = 0

local function volume(nos)
  eixoX:set(0, 0, 0)
  eixoY:set(0, 0, 0)
  eixoZ:set(0, 0, 0)
  centro:set(0, 0, 0)
  local massa, soma = 0, 0
  for i = 1, #nos do
    local no = nos[i]
    local p = obj:getNodePosition(no.cid) * no.massa
    centro:setAdd(p)
    eixoX:setAdd(p * no.x)
    eixoY:setAdd(p * no.y)
    eixoZ:setAdd(p * no.z)
    massa = massa + no.massa
    soma = soma + no.massa * no.x * no.x
  end
  centro:setScaled(1 / massa)
  return eixoX:dot(eixoY:cross(eixoZ)) / (soma * soma * soma)
end

-- volume da celula mais apertada da grade
local function menorCelula()
  for i = 1, #todos do
    local no = todos[i]
    local p = obj:getNodePosition(no.cid)
    no.px, no.py, no.pz = p.x, p.y, p.z
  end
  local menor = math.huge
  for i = 1, #celulas do
    local c = celulas[i]
    local a, b, d, e, f, g, h, j = c[1], c[2], c[3], c[4], c[5], c[6], c[7], c[8]
    -- soma das 4 arestas em cada direcao
    local ux, uy, uz = b.px - a.px + e.px - d.px + g.px - f.px + j.px - h.px, b.py - a.py + e.py - d.py + g.py - f.py + j.py - h.py, b.pz - a.pz + e.pz - d.pz + g.pz - f.pz + j.pz - h.pz
    local vx, vy, vz = d.px - a.px + e.px - b.px + h.px - f.px + j.px - g.px, d.py - a.py + e.py - b.py + h.py - f.py + j.py - g.py, d.pz - a.pz + e.pz - b.pz + h.pz - f.pz + j.pz - g.pz
    local wx, wy, wz = f.px - a.px + g.px - b.px + h.px - d.px + j.px - e.px, f.py - a.py + g.py - b.py + h.py - d.py + j.py - e.py, f.pz - a.pz + g.pz - b.pz + h.pz - d.pz + j.pz - e.pz
    menor = math.min(menor, ux * (vy * wz - vz * wy) + uy * (vz * wx - vx * wz) + uz * (vx * wy - vy * wx))
  end
  return menor / (64 * volumeCelula)
end

-- velocidade dos nos em relacao ao centro: balanco e giro
local function agitacao()
  local media, massa, soma = vec3(), 0, 0
  for i = 1, #todos do
    local no = todos[i]
    no.vel = vec3(obj:getNodeVelocityVector(no.cid))
    media:setAdd(no.vel * no.massa)
    massa = massa + no.massa
  end
  media:setScaled(1 / massa)
  for i = 1, #todos do
    soma = soma + todos[i].massa * (todos[i].vel - media):squaredLength()
  end
  return math.sqrt(soma / massa)
end

local function trocarLados()
  for i = 1, #todos do
    local no = todos[i]
    no.pos = vec3(obj:getNodePosition(no.cid))
    no.vel = vec3(obj:getNodeVelocityVector(no.cid))
  end
  for i = 1, #todos do
    local no = todos[i]
    if no.oposto ~= no then
      obj:setNodePosition(no.cid, no.oposto.pos)
    end
  end
  acertarVelocidade = true -- o resto e no proximo passo da fisica
  desdeTroca = 0
end

-- primeiro palpite: as duas arestas que melhor definem um plano, com a terceira a direita delas
local function chutarCubo()
  local xy, yz, zx = eixoX:cross(eixoY), eixoY:cross(eixoZ), eixoZ:cross(eixoX)
  local a, b, c = xy:squaredLength(), yz:squaredLength(), zx:squaredLength()
  if a >= b and a >= c then
    cuboX:set(eixoX:normalized())
    cuboZ:set(xy:normalized())
    cuboY:set(cuboZ:cross(cuboX))
  elseif b >= c then
    cuboY:set(eixoY:normalized())
    cuboX:set(yz:normalized())
    cuboZ:set(cuboX:cross(cuboY))
  else
    cuboZ:set(eixoZ:normalized())
    cuboY:set(zx:normalized())
    cuboX:set(cuboY:cross(cuboZ))
  end
end

-- gira o cubo ate combinar com o bloco; assim o puxao tambem nao faz o bloco rodar
local function alinharCubo(vezes)
  for _ = 1, vezes do
    local giro = cuboX:cross(eixoX) + cuboY:cross(eixoY) + cuboZ:cross(eixoZ)
    giro = giro / (math.abs(cuboX:dot(eixoX) + cuboY:dot(eixoY) + cuboZ:dot(eixoZ)) + 1e-12)
    local angulo = giro:length()
    if angulo < 1e-6 then break end
    local e, s, c = giro / angulo, math.sin(angulo), math.cos(angulo)
    cuboX:set(cuboX * c + e:cross(cuboX) * s + e * (e:dot(cuboX) * (1 - c)))
    cuboY:set(cuboY * c + e:cross(cuboY) * s + e * (e:dot(cuboY) * (1 - c)))
    cuboZ:set(cuboX:cross(cuboY))
  end
end

-- a soma das forcas e zero: o puxao muda a forma do bloco, nao o lugar
local function puxar()
  volume(todos)
  alinharCubo(2)
  local longe = 0
  for i = 1, #todos do
    local no = todos[i]
    no.falta = cuboX * no.x + cuboY * no.y + cuboZ * no.z + centro - obj:getNodePosition(no.cid)
    longe = math.max(longe, no.falta:squaredLength())
  end
  local puxao = PUXAO_MINIMO + (PUXAO_MAXIMO - PUXAO_MINIMO) * math.min(1, tempoPuxando / SUBIDA)
  local escala = puxao * PASSOS / (math.sqrt(longe) + 1e-9)
  for i = 1, #todos do
    local no = todos[i]
    obj:applyForceVector(no.cid, no.falta * (escala * no.massa))
  end
end

local function soltar()
  puxando, tempoPreso = false, 0
end

-- a forma esta errada e parada? olha de vez em quando e liga ou desliga o puxao
local function olharForma(dt)
  local menor = menorCelula()
  if puxando then
    if menor > VOLUME_SOLTO or agitacao() > 8 * quieto then
      soltar()
    elseif tempoPuxando > DESISTE then
      soltar()
      espera = math.min(espera * 2, ESPERA_MAXIMA)
    end
  elseif menor > VOLUME_PRESO then
    tempoPreso, espera = 0, esperaInicial
    if desdeTroca > 1 then trocas = 0 end
  elseif agitacao() > quieto then
    tempoPreso = 0
  else
    tempoPreso = tempoPreso + dt
    -- do avesso por inteiro ja e um cubo: puxar so arrastaria o bloco
    if tempoPreso > espera and volume(todos) > VOLUME_AVESSO then
      puxando, tempoPuxando, passo = true, 0, 0
      chutarCubo()
      alinharCubo(20)
    end
  end
end

local function updateGFX(dt)
  if dt <= 0 or not todos[1] then return end

  desdeTroca = desdeTroca + dt
  if trocas < MAXIMO_TROCAS and desdeTroca > ESPERA_TROCA and volume(cantos) < VOLUME_AVESSO and volume(todos) < VOLUME_AVESSO then
    trocas = trocas + 1
    trocarLados()
    soltar()
    return
  end

  if puxando then tempoPuxando = tempoPuxando + dt end
  desdeOlhada = desdeOlhada + dt
  if desdeOlhada >= INTERVALO then
    olharForma(desdeOlhada)
    desdeOlhada = 0
  end
end

-- roda a cada passo da fisica, quase sempre sem nada para fazer
local function update(dt)
  if acertarVelocidade then
    acertarVelocidade = false
    for i = 1, #todos do
      local no = todos[i]
      if no.oposto ~= no then
        local falta = no.oposto.vel - obj:getNodeVelocityVector(no.cid)
        obj:applyForceVector(no.cid, falta * (no.massa / dt))
      end
    end
  elseif puxando then
    passo = passo + 1
    if passo >= PASSOS then
      passo = 0
      puxar()
    end
  end
end

local function reset()
  desdeTroca, desdeOlhada, tempoPreso, tempoPuxando, passo = 0, 0, 0, 0, 0
  acertarVelocidade, puxando = false, false
  trocas, espera = 0, esperaInicial
end

local function init()
  todos, cantos, celulas = {}, {}, {}

  local minimo, maximo, total = vec3(1e9, 1e9, 1e9), vec3(-1e9, -1e9, -1e9), 0
  for _, n in pairs(v.data.nodes) do
    if n.tag == "gelatina" then
      minimo:setMin(n.pos)
      maximo:setMax(n.pos)
      total = total + 1
    end
  end
  if total == 0 then return end

  local lado = maximo.x - minimo.x
  local n = math.floor(total ^ (1 / 3) + 0.5) -- nos por aresta
  local espaco = lado / (n - 1)
  volumeCelula = espaco * espaco * espaco
  esperaInicial, quieto = ESPERA_PUXAO * math.sqrt(lado), QUIETO * math.sqrt(lado)
  reset()

  local grade = {}
  local function chave(i, j, k)
    return (k * n + j) * n + i
  end
  for _, no in pairs(v.data.nodes) do
    if no.tag == "gelatina" then
      local i = math.floor((no.pos.x - minimo.x) / espaco + 0.5)
      local j = math.floor((no.pos.y - minimo.y) / espaco + 0.5)
      local k = math.floor((no.pos.z - minimo.z) / espaco + 0.5)
      grade[chave(i, j, k)] = {
        cid = no.cid, massa = obj:getNodeMass(no.cid), i = i, j = j, k = k,
        x = i * espaco - lado / 2, y = j * espaco - lado / 2, z = k * espaco - lado / 2,
      }
    end
  end
  for q = 0, n * n * n - 1 do
    local no = grade[q]
    if not no then
      log("E", "gelatina", "falta um no na grade; o bloco fica so com as barras")
      todos, cantos, celulas = {}, {}, {}
      return
    end
    table.insert(todos, no)
    local i, j, k = no.i, no.j, no.k
    no.oposto = grade[chave(n - 1 - i, j, k)]
    if i % (n - 1) == 0 and j % (n - 1) == 0 and k % (n - 1) == 0 then
      table.insert(cantos, no)
    end
    if i < n - 1 and j < n - 1 and k < n - 1 then
      table.insert(celulas, {
        no, grade[chave(i + 1, j, k)], grade[chave(i, j + 1, k)], grade[chave(i + 1, j + 1, k)],
        grade[chave(i, j, k + 1)], grade[chave(i + 1, j, k + 1)], grade[chave(i, j + 1, k + 1)], grade[chave(i + 1, j + 1, k + 1)],
      })
    end
  end
end

M.init = init
M.reset = reset
M.update = update
M.updateGFX = updateGFX

return M
