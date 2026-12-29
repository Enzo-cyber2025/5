# Fonte dos dados

`sorteios-megasena.csv` — histórico completo da Mega-Sena, um concurso por linha.

| Campo | Conteúdo |
|---|---|
| `concurso` | número do concurso (1 a 3.099) |
| `data` | data do sorteio (AAAA-MM-DD) |
| `dezenas` | as 6 dezenas sorteadas, em ordem crescente, com dois dígitos |
| `maior_dezena` | maior dezena do sorteio (coluna calculada pelo compilador) |
| `todas_ate_31` | 1 quando todas as dezenas são ≤ 31 (coluna calculada) |
| `ganhadores_faixa_principal` | número de apostas ganhadoras da sena |

**Origem:** resultados oficiais publicados pela Caixa Econômica Federal, compilados pelo
projeto *Mundo das Loterias* — https://github.com/eduardoapr/sorteios-loterias-caixa
(retrato de 2026-12-28; DOI 10.5281/zenodo.25696306). Licença CC BY 4.0 para o layout e as
colunas calculadas; os resultados dos sorteios são publicados pela Caixa sob seus próprios
termos de uso.

**Validação independente:** os 3.090 concursos em comum com a base do projeto
`cristianmacedo/senalytics` foram comparados campo a campo (data e as 6 dezenas) —
zero divergências.

**Atualização:** os concursos posteriores ao 3.099 (15/12/2026) não estão neste arquivo.
Para atualizar, baixe a versão mais recente do repositório de origem e mantenha as mesmas
colunas; o script `analise.py` valida número de dezenas, unicidade, faixa 1–60, sequência de
concursos e ordem das datas na leitura.
