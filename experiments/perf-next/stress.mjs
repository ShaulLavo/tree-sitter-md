import assert from 'node:assert/strict';
import {isDeepStrictEqual} from 'node:util';
import {resolve} from 'node:path';
import {pathToFileURL} from 'node:url';
import {fixtures,methods} from '../../tests/helpers/incremental-fixtures.mjs';
const paths=process.argv.slice(2).map(p=>resolve(p));
assert.equal(paths.length,2,'baseline and candidate paths required');
const [base,candidate]=await Promise.all(paths.map(p=>import(pathToFileURL(p+'/js/index.js'))));
await base.init();await candidate.init();
let comparisons=0,edits=0;
const baselineDivergences=[];
function check(a,b,f,g,text,tag){
 f.setText(text);g.setText(text);
 const n=text.length;
 for(const [from,to]of [[0,n],[Math.floor(n/3),Math.min(n,Math.floor(n/3)+500)]]){
  for(const method of methods){
   const av=a[method](from,to),bv=b[method](from,to),fv=f[method](from,to),gv=g[method](from,to);
   assert.deepEqual(bv,av,tag+' incremental cross-build '+method);comparisons++;
   assert.deepEqual(fv,gv,tag+' fresh cross-build '+method);comparisons++;
   // Preserve and report pre-existing failures, never label these as fresh-parse
   // successes. The performance candidate must introduce no changed outcome.
   const baselineFresh=isDeepStrictEqual(av,gv),candidateFresh=isDeepStrictEqual(bv,fv);
   assert.equal(candidateFresh,baselineFresh,tag+' changed incremental/fresh status '+method);comparisons++;
   if(!baselineFresh)baselineDivergences.push({tag,from,to,method});
  }
 }
 assert.equal(a.lineCount,b.lineCount);assert.equal(b.lineCount,f.lineCount);comparisons+=2;
 for(const row of [0,1,Math.floor(b.lineCount/2),b.lineCount]){assert.equal(a.rowStart(row),b.rowStart(row));assert.equal(b.rowStart(row),f.rowStart(row));comparisons+=2;}
}
function stressFixture(gfm,fi){
 const a=new base.MarkdownDocument({gfm}),b=new candidate.MarkdownDocument({gfm}),f=new candidate.MarkdownDocument({gfm}),g=new base.MarkdownDocument({gfm});
 let text=fixtures[fi],seed=4567+fi;
 try{
  a.setText(text);b.setText(text);check(a,b,f,g,text,`initial ${fi}/${gfm}`);a.reparse();b.reparse();
  // Mutations and their inverse exercise source removal/reinsertion, Unicode
  // boundaries, container layout, dirty reference maps and leaf-cache reuse.
  for(let i=0;i<160;i++){
   seed=(Math.imul(seed,1664525)+1013904223)>>>0;
   const at=seed%(text.length+1),stop=Math.min(text.length,at+(i%3));
   const old=text.slice(at,stop),ins=['x','\n','>','[missing]: /now\n\n','|','*','😀','\ud800','\0','\\|','\t'][i%11];
   const before=text,next=text.slice(0,at)+ins+text.slice(stop);
   a.edit(at,stop,ins);b.edit(at,stop,ins);edits++;text=next;
   check(a,b,f,g,text,`${fi}/${gfm}/${i}`);
   a.edit(at,at+ins.length,old);b.edit(at,at+ins.length,old);edits++;text=before;
   check(a,b,f,g,text,`undo ${fi}/${gfm}/${i}`);
  }
 }finally{a.dispose();b.dispose();f.dispose();g.dispose();}
}
for(const gfm of [false,true])for(let fi=0;fi<fixtures.length;fi++)stressFixture(gfm,fi);
console.log(JSON.stringify({fixtures:fixtures.length,gfmModes:2,edits,comparisons,newRegressions:0,baselineFreshDivergences:baselineDivergences.length,baselineDivergences}));
