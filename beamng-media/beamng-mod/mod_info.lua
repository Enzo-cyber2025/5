-- MediaDeck — sistema multimídia para BeamNG.drive
-- Adiciona um "celular" com player de mídia e ponte para Android Auto,
-- controlado pelo software de apoio (bridge) deste repositório.
local M = {}

M.name = 'MediaDeck - Multimidia e Android Auto'
M.author = 'Enzo-cyber2025'
M.version = '1.0.0'
M.description = [[
Sistema multimidia nos carros: um icone no canto da tela abre o
"celular" do veículo. O dispositivo emulado (Android 13, 4 GB de RAM)
roda o app MediaDeck e se conecta ao Android Auto real; o bridge
(bridge/server.js) faz a ponte entre o jogo, o emulador e o Android Auto.
]]

return M
