// SPDX-License-Identifier: GPL-2.0-or-later
// node xbox/tests/probe-regression.cjs probe.log [candidate.log]
// No arguments runs the v57 fixture and negative tests. Never executes guest code.
const fs = require('node:fs');
const assert = require('node:assert/strict');
const target = 'NWtTN10cJzE#libSceLibcInternalExt';
const traceIn='Module init: entered sceLibcHeapGetTraceInfo';
const traceOut='Module init: returned from sceLibcHeapGetTraceInfo';
function parse(raw) {
  const s = raw.replace(/\r/g,'').trim();
  assert.equal(s.match(/TLOU Xbox diagnostic:/g)?.length,1,'Expected one diagnostic run');
  const version=Number(s.match(/^TLOU Xbox diagnostic: [^\n]*?\bv(\d+)\b/m)?.[1]);
  assert(Number.isSafeInteger(version),'Missing diagnostic version');
  const entries = new Map();
  for (const [,index,name] of s.matchAll(/^Pending import \[(\d+)\]: (\S+)$/gm)) {
    assert(!entries.has(+index),'Duplicate index '+index);
    entries.set(+index,name);
  }
  const inventory = s.match(/^Game import inventory: host=(\d+) native=(\d+) mixed=(\d+) pending=(\d+) unreferenced=(\d+)/m);
  assert(inventory,'Missing inventory');
  assert.equal(entries.size,+inventory[4],'Incomplete pending list');
  const lines=s.split('\n');
  const start=lines.findIndex(line=>line.startsWith('Game module 0 initializer: START'));
  const heap=lines.indexOf('Module init: completed application heap registration');
  assert(start>=0 && heap>start,'Heap registration did not complete after initializer start');
  let hostTraceRelocations;
  if (version>=77) {
    const reports=lines.filter(line=>line.startsWith('Heap trace relocations ['));
    assert.equal(reports.length,1,'Expected exactly one heap trace relocation report');
    const report=reports[0].match(/^Heap trace relocations \[673\]: host-functions=(\d+) native-functions=0 missing-functions=0 data=0$/);
    assert(report,'Unexpected binding or kind at import 673');
    const applied=lines.findIndex(line=>/^Game relocations applied: PASS, count=\d+$/.test(line));
    const table=lines.findIndex(line=>line.startsWith('Game import inventory:'));
    const entry=lines.indexOf('Module init: entered application heap registration');
    assert(applied>=0 && applied<lines.indexOf(reports[0]) && lines.indexOf(reports[0])<table &&
      table<start && start<entry && entry<heap,'Out-of-order relocation or registration markers');
    hostTraceRelocations=Number(report[1]);
    assert(Number.isSafeInteger(hostTraceRelocations) && hostTraceRelocations>0 &&
      hostTraceRelocations<=Number(lines[applied].split('count=')[1]),'Invalid relocation count at import 673');
    assert(!entries.has(673),'Import 673 still pending');
  }
  const stop=s.match(/Module init: PENDING function (\S+)$/)?.[1];
  if(stop) assert([...entries.values()].includes(stop),'Stop absent from pending list');
  const entered=lines.indexOf(traceIn);
  const returned=lines.indexOf(traceOut);
  const traced=entered>heap &&
    returned>entered && lines.lastIndexOf(traceIn)===entered && lines.lastIndexOf(traceOut)===returned;
  return {entries,stop,version,traced,hostTraceRelocations,last:lines.at(-1),counts:inventory.slice(1).map(Number)};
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
  if (b.version>=69) assert(b.traced,'Missing or out-of-order heap trace entry/return after registration');
  if (b.version>=77) {
    const total=p=>p.counts.reduce((sum,n)=>sum+n,0);
    assert.equal(total(a),total(b),'Import inventory size changed');
  }
  console.log({added,removed:diff(a,b),last:b.last,heapTraceReturned:b.traced,
    hostTraceRelocations:b.hostTraceRelocations});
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
  const older=fixture.replace('Pending import [673]: '+target,'')
    .replace('pending=553','pending=552').replace(target,'mock0');
  compare(p,parse(older)); // pre-v69: inventory only
  const candidate=older.replace('v57','startup checkpoints v69 (prepared game image diagnostic)');
  const pair=traceIn+'\r\n'+traceOut+'\r\n';
  const ordered=candidate.replace('Module init: PENDING',pair+'Module init: PENDING');
  assert.equal(parse(ordered).version,69);
  assert.throws(()=>parse(candidate.replace('v69','unknown')),/version/);
  assert.throws(()=>parse(ordered.replace('registration','registration incomplete')),/Heap registration/);
  compare(p,parse(ordered));
  for (const bad of [candidate,ordered.replace(traceOut,''),ordered.replace(traceIn,''),
      ordered.replace(pair,traceOut+'\n'+traceIn+'\n'),
      candidate.replace('Module init: completed',pair+'Module init: completed'),
      ordered.replace(pair,pair+pair)]) {
    assert.throws(()=>compare(p,parse(bad)),/Missing or out-of-order/);
  }
  const report='Heap trace relocations [673]: host-functions=2 native-functions=0 missing-functions=0 data=0';
  const current=ordered.replace('v69','v77')
    .replace('Game import inventory: host=36',
      'Game relocations applied: PASS, count=75960\r\n'+report+'\r\nGame import inventory: host=37')
    .replace('Module init: completed','Module init: entered application heap registration\r\nModule init: completed');
  compare(p,parse(current));
  for (const bad of [current.replace(report,''),current.replace(report,report+'\r\n'+report),
      current.replace('host-functions=2','host-functions=0'),current.replace('host-functions=2','host-functions=75961'),
      current.replace('native-functions=0','native-functions=1'),current.replace('data=0','data=1'),
      current.replace('host=37','host=36'),current.replace('entered application','skipped application'),
      current.replace(traceOut,'')]) {
    assert.throws(()=>compare(p,parse(bad)));
  }
  console.log('Self-tests passed');
}
