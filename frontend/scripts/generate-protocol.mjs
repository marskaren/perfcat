import { readFile, writeFile } from 'node:fs/promises';
import Ajv2020 from 'ajv/dist/2020.js';
import standaloneCode from 'ajv/dist/standalone/index.js';
import runtime from 'ajv/dist/runtime/ucs2length.js';

const schema = new URL('../../protocol/protocol.schema.json', import.meta.url);
const target = new URL('../src/generated/protocol-validator.js', import.meta.url);
const ajv = new Ajv2020({ strict: false, allErrors: true, code: { source: true, esm: true } });
const validate = ajv.compile(JSON.parse(await readFile(schema, 'utf8')));

// The browser has no CommonJS loader. Inline the Unicode length helper
// emitted by the locked Ajv version and reject other runtime dependencies.
const length = runtime.default;
const code = standaloneCode(ajv, validate).replace(` = ${length.code};`, `=${length};`);
if (/\brequire\(/.test(code)) throw new Error('Unexpected CommonJS dependency in protocol validator');
await writeFile(target, '// Generated from protocol/protocol.schema.json; do not edit.\n' + code);
