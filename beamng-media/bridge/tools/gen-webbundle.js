#!/usr/bin/env node
// Gera lib/webbundle.js com o conteúdo da pasta web embutido — o exe
// (Bun/pkg) serve a UI do "celular" sem depender de arquivos externos.
'use strict';

const fs = require('fs');
const path = require('path');

const WEB = path.join(__dirname, '..', 'web');
const OUT = path.join(__dirname, '..', 'lib', 'webbundle.js');

const files = fs.readdirSync(WEB).filter((f) => fs.statSync(path.join(WEB, f)).isFile());
const entries = files.map((f) => {
  const content = fs.readFileSync(path.join(WEB, f), 'utf8');
  return `  '/${f}': ${JSON.stringify(content)}`;
});

const out = `// GERADO por tools/gen-webbundle.js — não edite à mão.
'use strict';
module.exports = {
${entries.join(',\n')}
};
`;

fs.writeFileSync(OUT, out);
console.log(`[gen-webbundle] ${files.length} arquivos → lib/webbundle.js`);
