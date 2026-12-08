import {readFile,readdir} from 'node:fs/promises';
import path from 'node:path';
import {createRequire} from 'node:module';
const repo=path.resolve(import.meta.dirname,'..');
const require=createRequire(path.join(repo,'frontend/package.json'));
const ts=require('typescript');
const schema=JSON.parse(await readFile(path.join(repo,'protocol/protocol.schema.json'),'utf8'));
const declared=new Set(schema.$defs.command.properties.name.enum);
const implemented=new Set();
for(const file of await readdir(path.join(repo,'core/src'))){
  if(!/^coordinator.*\.(cpp|inc)$/.test(file))continue;
  const text=await readFile(path.join(repo,'core/src',file),'utf8');
  for(const match of text.matchAll(/\bname\s*==\s*"([a-z_]+)"/g))implemented.add(match[1]);
}
const used=new Set();
function literals(node){if(ts.isStringLiteral(node))used.add(node.text);else if(ts.isConditionalExpression(node)){literals(node.whenTrue);literals(node.whenFalse);}}
for(const file of await readdir(path.join(repo,'frontend/src'))){
  if(!/\.tsx?$/.test(file)||/\.test\./.test(file))continue;
  const source=ts.createSourceFile(file,await readFile(path.join(repo,'frontend/src',file),'utf8'),ts.ScriptTarget.Latest,true,file.endsWith('tsx')?ts.ScriptKind.TSX:ts.ScriptKind.TS);
  const visit=node=>{if(ts.isCallExpression(node)&&ts.isPropertyAccessExpression(node.expression)&&node.expression.name.text==='command'&&node.arguments[0])literals(node.arguments[0]);ts.forEachChild(node,visit);};visit(source);
}
const errors=[];
for(const command of implemented)if(!declared.has(command))errors.push(`Core command missing from schema: ${command}`);
for(const command of declared)if(!implemented.has(command))errors.push(`Schema command has no Core dispatch: ${command}`);
for(const command of used)if(!declared.has(command))errors.push(`Frontend command missing from schema: ${command}`);
if(declared.size!==schema.$defs.command.properties.name.enum.length)errors.push('Duplicate schema command');
if(errors.length)throw new Error(errors.join('\n'));
console.log(`Protocol command contract: ${declared.size} Core/schema commands and ${used.size} frontend commands agree. Rust embeds this same schema; frontend validation is generated from it.`);
