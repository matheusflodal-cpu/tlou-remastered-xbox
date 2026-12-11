// SPDX-License-Identifier: GPL-2.0-or-later
// node xbox/tests/probe-regression.cjs probe.log [candidate.log]
// No arguments runs the v57 fixture and negative tests. Never executes guest code.
const fs = require('node:fs');
const assert = require('node:assert/strict');
const target = 'NWtTN10cJzE#libSceLibcInternalExt';
function parse(raw) {
  const s = raw.replace(/\r/g,'').trim();
  assert.equal(s.match(/TLOU Xbox diagnostic:/g)?.length,1,'Expected one diagnostic run');
  const entries = new Map();
  for (const [,index,name] of s.matchAll(/^Pending import \[(\d+)\]: (\S+)$/gm)) {
    assert(!entries.has(+index),'Duplicate index '+index);
    entries.set(+index,name);
  }
  const inventory = s.match(/^Game import inventory: host=(\d+) native=(\d+) mixed=(\d+) pending=(\d+) unreferenced=(\d+)/m);
  assert(inventory,'Missing inventory');
  assert.equal(entries.size,+inventory[4],'Incomplete pending list');
  const start=s.indexOf('Game module 0 initializer: START');
  const heap=s.indexOf('Module init: completed application heap registration');
  assert(start>=0 && heap>start,'Heap registration did not complete after initializer start');
  const stop=s.match(/Module init: PENDING function (\S+)$/)?.[1];
  if(stop) assert([...entries.values()].includes(stop),'Stop absent from pending list');
  return {entries,stop,last:s.split('\n').at(-1),counts:inventory.slice(1).map(Number)};
}
function baseline(raw) {
  const p=parse(raw);
  assert.deepEqual(p.counts,[36,129,0,553,0]);
  assert.equal(p.entries.get(673),target);
  assert.equal(p.stop,target);
  return p;
}
function compare(a,b) {
  const diff=(x,y)=>[...new Set(x.entries.values())].filter(n=>![...y.entries.values()].includes(n));
  const added=diff(b,a);
  console.log({added,removed:diff(a,b),last:b.last});
  assert.equal(added.length,0,'New pending symbols');
  assert(![...b.entries.values()].includes(target),'v57 blocker remains pending');
  assert(b.stop || /^Game module 0 initializer returned 0$/.test(b.last),'Unconfirmed end of trace');
}
const [, ,file,next]=process.argv;
if(file) {
  const p=baseline(fs.readFileSync(file,'utf8'));
  console.log(p.counts,p.last);
  if(next) compare(p,parse(fs.readFileSync(next,'utf8')));
} else {
  const fixture=['TLOU Xbox diagnostic: v57',...Array.from({length:553},(_,i)=>
    'Pending import ['+(121+i)+']: '+(i===552?target:'mock'+i)),
    'Game import inventory: host=36 native=129 mixed=0 pending=553 unreferenced=0',
    'Game module 0 initializer: START','Module init: completed application heap registration',
    'Module init: PENDING function '+target].join('\r\n');
  const p=baseline(fixture);
  assert.throws(()=>baseline(fixture.replace('[122]','[121]')));
  assert.throws(()=>baseline(fixture.replace('pending=553','pending=552')));
  assert.throws(()=>baseline(fixture.replace('completed','failed')));
  assert.throws(()=>compare(p,p));
  compare(p,parse(fixture.replace('Pending import [673]: '+target,'').replace('pending=553','pending=552').replace(target,'mock0')));
  console.log('Self-tests passed');
}
