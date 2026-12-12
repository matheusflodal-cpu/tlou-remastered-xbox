// SPDX-License-Identifier: GPL-2.0-or-later
// node xbox/tests/probe-regression.cjs probe.log [candidate.log]
// No arguments runs the v57 fixture and negative tests. Never executes guest code.
const fs = require('node:fs');
const assert = require('node:assert/strict');
const target = 'NWtTN10cJzE#libSceLibcInternalExt';
const traceIn='Module init: entered sceLibcHeapGetTraceInfo';
const traceOut='Module init: returned from sceLibcHeapGetTraceInfo';
const complete='Module init: all linked initializers returned 0 (entry not called)';
function linkedProgress(lines,moduleCount,stop) {
  assert(moduleCount>=1 && moduleCount<=16,'Missing or invalid module count');
  const events=lines.filter(l=>/^(Game module |Module init: )/.test(l));
  const registration=events[0]?.match(/^Module init: registered prepared image as handle 0, segment records=(\d+)$/);
  assert(registration && +registration[1]>=1 && +registration[1]<=64,'Missing main image registration');
  let pos=1;
  const expect=line=>assert.equal(events[pos++],line,'Unexpected initializer sequence at '+line);
  for (let m=0;m<moduleCount;m++) {
    const start=events[pos++]?.match(/^Game module (\d+) initializer: START offset=(\d+)$/);
    assert(start && +start[1]===m && Number.isSafeInteger(+start[2]),'Missing or out-of-order initializer '+m);
    if (!m) expect('Module init: attaching guest thread');
    expect('Module init: calling guest initializer');
    if (!m) {
      expect('Module init: entered application heap registration');
      expect('Module init: completed application heap registration');
      expect(traceIn);
      expect(traceOut);
    }
    if (stop && pos===events.length-1 && events[pos]===lines.at(-1)) {
      return {completed:m,stoppedIn:m};
    }
    expect('Game module '+m+' initializer returned 0');
  }
  expect(complete);
  assert(pos===events.length && lines.at(-1)===complete,'Unexpected end of initializer sequence');
  return {completed:moduleCount};
}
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
  const exitLine=lines.at(-1).match(/^Module init: guest _exit status=(-?\d+)$/);
  const exitStatus=exitLine ? Number(exitLine[1]) : undefined;
  if (exitLine) {
    assert(version>=85 && Number.isInteger(exitStatus) && exitStatus>=-2147483648 &&
      exitStatus<=2147483647,'Invalid guest exit status');
    assert(!entries.has(651),'Exit import still pending');
    assert(lines.includes(traceOut),'Guest _exit('+exitStatus+') before heap trace returned');
  }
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
  const counts=inventory.slice(1).map(Number);
  const tables=s.match(/^Game image tables: PASS, modules=(\d+) imports=(\d+) relocations=(\d+)$/m);
  const layout=tables?.slice(1).map(Number);
  let progress;
  if (version>=79) {
    assert(layout && layout[1]===counts.reduce((a,b)=>a+b,0),'Inconsistent import count');
    assert(lines.includes('Game relocations applied: PASS, count='+layout[2]),'Inconsistent relocation count');
    if (version>=80) {
      const reports=lines.filter(line=>line.startsWith('Game red zone:'));
      assert.equal(reports.length,1,'Expected one coverage report');
      const coverage=lines.indexOf(reports[0]);
      assert(/^Game red zone: applied=\d+ skipped=0 TCB rewrites=\d+$/.test(reports[0]) &&
        coverage>lines.findIndex(line=>line.startsWith('Game import inventory:')) &&
        coverage<lines.findIndex(line=>line.startsWith('Module init: registered prepared image')),
        'Missing or incomplete red-zone coverage before module setup');
    }
    if (version>=84) {
      const slots=lines.filter(l=>l.startsWith('Heap function slots after patches:'));
      assert.equal(slots.length,1,'Expected exactly one heap slot check');
      const check=slots[0].match(/^Heap function slots after patches: verified=(\d+)$/);
      const at=lines.indexOf(slots[0]);
      // At least one registration slot in addition to all 673 functions.
      assert(check && +check[1]>hostTraceRelocations && +check[1]<=layout[2] &&
        at>lines.findIndex(l=>l.startsWith('Game red zone:')) &&
        at<lines.findIndex(l=>l.startsWith('Module init: registered prepared image')),
        'Invalid heap slot count or order');
    }
    progress=linkedProgress(lines,layout[0],stop || exitLine);
  }
  return {entries,stop,exitStatus,version,traced,hostTraceRelocations,last:lines.at(-1),counts,layout,progress};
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
  if (b.version>=79 && a.layout) assert.deepEqual(b.layout,a.layout,'Different prepared table counts');
  if (file && next) console.log({added,removed:diff(a,b),last:b.last,heapTraceReturned:b.traced,
    hostTraceRelocations:b.hostTraceRelocations,linkedModules:b.progress});
  if (b.exitStatus!==undefined)
    assert.fail('Guest _exit('+b.exitStatus+') interrupted initializer '+b.progress.stoppedIn);
  assert.equal(added.length,0,'New pending symbols');
  assert(![...b.entries.values()].includes(target),'v57 blocker remains pending');
  assert(b.stop || (b.version>=79 ? b.last===complete : b.last==='Game module 0 initializer returned 0'),
    'Unconfirmed end of trace');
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
  const tables='Game image tables: PASS, modules=2 imports=718 relocations=75960';
  const inFirst=current.replace('v77','v79').replace('Game relocations applied:',tables+'\nGame relocations applied:')
    .replace('Game module 0 initializer: START',
      'Module init: registered prepared image as handle 0, segment records=6\nGame module 0 initializer: START offset=28672\nModule init: attaching guest thread\nModule init: calling guest initializer');
  const end0='Game module 0 initializer returned 0';
  const start1='Game module 1 initializer: START offset=24592';
  const end1='Game module 1 initializer returned 0';
  const blocked='Module init: PENDING function mock0';
  const inSecond=inFirst.replace(blocked,[end0,start1,'Module init: calling guest initializer',blocked].join('\n'));
  const finished=inSecond.replace(blocked,end1+'\n'+complete);
  assert.deepEqual(parse(inFirst).progress,{completed:0,stoppedIn:0});
  assert.deepEqual(parse(inSecond).progress,{completed:1,stoppedIn:1});
  assert.deepEqual(parse(finished).progress,{completed:2});
  compare(p,parse(finished));
  for (const bad of [inFirst.replace(blocked,end0),finished.replace(end0,''),
      finished.replace(start1,'Game module 0 initializer: START offset=24592'),
      finished.replace(end1,''),finished.replace(end1,end1+'\n'+end1),
      finished.replace(end0,end0.replace('returned 0','returned -37')),
      finished.replace(complete,''),finished.replace('modules=2','modules=1'),
      finished.replace('imports=718','imports=717'),finished.replace('relocations=75960','relocations=1'),
      finished.replace(tables,''),finished.replace('segment records=6','segment records=0'),finished.replace(start1,start1+'\nModule init: attaching guest thread'),
      finished.replace(traceOut,'').replace(end0,end0+'\n'+traceOut)]) {
    assert.throws(()=>parse(bad));
  }
  const coverage='Game red zone: applied=2 skipped=0 TCB rewrites=1';
  const covered=finished.replace('v79','v80').replace('Module init: registered',coverage+'\nModule init: registered');
  compare(p,parse(covered));
  for (const bad of [covered.replace(coverage,''),covered.replace('skipped=0','skipped=1'),
      covered.replace(coverage,coverage+'\n'+coverage),covered.replace(coverage,'')+'\n'+coverage]) {
    assert.throws(()=>parse(bad));
  }
  const slots='Heap function slots after patches: verified=3';
  const verified=covered.replace('v80','v84').replace(coverage,coverage+'\n'+slots);
  compare(p,parse(verified));
  for (const bad of [verified.replace(slots,''),verified.replace('verified=3','verified=2'),
      verified.replace('verified=3','verified=75961'),verified.replace(slots,slots+'\n'+slots),
      verified.replace(coverage+'\n'+slots,slots+'\n'+coverage)]) assert.throws(()=>parse(bad));
  const latest=verified.replace('v84','v85').replace('Pending import [651]: mock530','')
    .replace('pending=552','pending=551').replace('host=37','host=38');
  compare(p,parse(latest));
  for (const status of [0,37,-1,256,-2147483648,2147483647]) {
    const exit='Module init: guest _exit status='+status;
    for (const [m,line] of [end0,end1].entries()) {
      const raw=latest.split(line)[0]+exit;
      const parsed=parse(raw);
      assert.equal(parsed.exitStatus,status);
      assert.deepEqual(parsed.progress,{completed:m,stoppedIn:m});
      assert.throws(()=>compare(p,parsed),/interrupted initializer/);
      assert.throws(()=>parse(raw+'\n'+complete));
      assert.throws(()=>parse(raw.replace(traceOut,'')),/before heap trace returned/);
    }
  }
  for (const status of ['2147483648','-2147483649','foo'])
    assert.throws(()=>parse(latest.split(end0)[0]+'Module init: guest _exit status='+status));
  console.log('Self-tests passed (synthetic log fixtures only)');
}
