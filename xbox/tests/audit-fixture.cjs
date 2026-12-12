// SPDX-License-Identifier: GPL-2.0-or-later
// Use only names from the baseline log. The offsets, kinds, native bindings
// and sparse zero payload are synthetic. No fixture inventory is published.
const assert=require('node:assert/strict');
const fs=require('node:fs');
const os=require('node:os');
const {createHash}=require('node:crypto');
const path=require('node:path');
const {spawnSync}=require('node:child_process');
const [binary,baseline]=process.argv.slice(2);
const log=fs.readFileSync(baseline,'utf8');
const names=Array.from({length:718},(_,i)=>'fixture'+i+'#test');
for(const [,index,name] of log.matchAll(/^Pending import \[(\d+)\]: (\S+)/gm)) names[+index]=name;
names[0]='p5EcQeEeJAE#libkernel';
const count=75960, bytes=1048576;
const header=[bytes,0,4,count,names.length,1];
const meta=[4096,0,0,0,0,2,
  8192,4096,8192,0,0,0,0,12288,4096,12288,0,0,0,0,
  2,1,8192,1,673,12288,1];
const ranges=[0,4096,5,4096,4096,6,8192,8192,5,16384,bytes-16384,6];
const words=[...header,...meta,...ranges];
const strings=8+words.length*8,records=strings+128*names.length;
const file=Buffer.alloc(records+count*32);
const set=(at,n)=>file.writeBigUInt64LE(BigInt(n),at);
file.write('G3PROBE5');
words.forEach((n,i)=>set(8+i*8,n));
names.forEach((s,i)=>file.write(s,strings+i*128,127));
const slot=i=>16384+i*8;
const put=(i,target,kind,value)=>[target,kind,value,0].forEach((x,k)=>set(records+i*32+k*8,x));
for(let i=0;i<count;i++) put(i,slot(i),i<names.length?1:0,i<names.length?i:0);
const dir=fs.mkdtempSync(path.join(os.tmpdir(),'tlou-audit-'));
try {
  const image=path.join(dir,'synthetic.bin'),fixture=path.join(dir,'synthetic.log');
  fs.writeFileSync(fixture,log.replace(/bytes=\d+ entry offset=\d+/,'bytes='+bytes+' entry offset=0')
    .replace(/initializer: START offset=\d+/,'initializer: START offset=8192'));
  const zone=path.join(dir,'synthetic-zone.bin');
  function run(error,extra=0,paired=false,testData=false) {
    fs.writeFileSync(image,file);
    if(!paired) fs.truncateSync(image,file.length+bytes+extra);
    const args=['--audit-v57',fixture,image];
    if(paired) {
      fs.appendFileSync(image,payload);
      args.push(zone);
    }
    const r=spawnSync(binary,args,{encoding:'utf8',timeout:10000});
    if(r.error) throw r.error;
    assert.equal(r.status,error?2:0,r.stderr);
    if(error) {
      assert(r.stderr.includes(error),r.stderr);
      assert(!r.stdout.includes('previously-pending-bound='));
    } else {
      assert(r.stdout.includes('Static [673] functions=1 data=0 source=host'));
      assert(r.stdout.includes(testData ? 'Static [208] functions=0 data=1 source=pending' :
        'Static [208] functions=1 data=0 source=host'));
      assert(r.stdout.includes(testData ? 'Static [651] functions=0 data=1 source=pending' :
        'Static [651] functions=1 data=0 source=host'));
      assert(r.stdout.includes('Static [669] functions=1 data=0 source=pending'));
      assert(r.stdout.includes('native=1 '));
      assert.equal(r.stdout.includes('SHA-256 matched, groups=1 TCB=1 heap slots intact'),paired);
    }
  }
  run();
  // Function imports must never satisfy data records.
  put(208,slot(208),2,208);
  put(651,slot(651),2,651);
  run(null,0,false,true);
  put(651,slot(651),1,651);
  put(208,slot(208),1,208);
  run('payload length',-1);
  run('payload length',1);
  file[strings+450*128]^=1;
  run('scoped NID mismatch');
  file[strings+450*128]^=1;
  put(673,slot(673),2,673);
  run('native export kind/range mismatch');
  put(673,slot(673),0,0);
  run('heap imports');
  put(673,slot(673),1,673);
  put(0,slot(0),2,0);
  run('heap imports');
  put(0,slot(0),1,0);
  for(const delta of [-7,0,7]) {
    put(count-1,slot(673)+delta,0,0);
    run('overlapping heap relocation');
  }
  put(count-1,slot(count-1),0,0);
  put(2,slot(2),0,0);
  run('unreferenced');
  put(2,slot(2),1,2);
  set(strings-8,0); // mapped targets become inaccessible after protection
  run('unreadable heap relocation');
  set(strings-8,6);
  const payload=Buffer.alloc(bytes);
  payload.set([0x65,0x48,0x8b,0x04,0x25,0,0,0,0],64);
  const table=Buffer.alloc(56+80+16+32);
  table.write('G3RZTAB1');
  table.writeBigUInt64LE(BigInt(bytes),8);
  createHash('sha256').update(payload).digest().copy(table,16);
  table.writeBigUInt64LE(BigInt(table.length-56),48);
  table.write('G3RZONE1',56);
  table.writeBigUInt64LE(BigInt(bytes),64);
  [16,1,32,1].forEach((v,i)=>table.writeUInt32LE(v,72+4*i));
  const g=56+80+16;
  table.writeBigUInt64LE(32n,g);
  table.writeUInt32LE(6,g+12);
  table.writeUInt16LE(1,g+16);
  table.writeUInt16LE(1,g+18);
  table.writeBigUInt64LE(32n,g+20);
  table.writeUInt16LE(1,g+28);
  table[g+31]=0xee;
  const adapted=fs.readFileSync(fixture,'utf8').replace(/Game red zone: applied=\d+ skipped=\d+ TCB rewrites=\d+/,
    'Game red zone: applied=1 skipped=0 TCB rewrites=1');
  fs.writeFileSync(fixture,adapted);
  fs.writeFileSync(zone,table);
  run(null,0,true);
  assert.deepEqual(fs.readFileSync(image),Buffer.concat([file,payload]));
  assert.deepEqual(fs.readFileSync(zone),table);
  payload[bytes-1]^=1;
  run('SHA-256 mismatch',0,true);
  payload[bytes-1]^=1;
  fs.writeFileSync(fixture,adapted.replace('TCB rewrites=1','TCB rewrites=2'));
  run('TCB count differs',0,true);
  fs.writeFileSync(fixture,adapted);
  // Expected byte at offset 69 was changed by the TCB pass before patching.
  table.writeBigUInt64LE(69n,g+20);
  fs.writeFileSync(zone,table);
  run('red-zone coverage',0,true);
  table.writeBigUInt64LE(BigInt(bytes+4096),64);
  fs.writeFileSync(zone,table);
  run('red-zone layout',0,true);
  console.log('PASS: synthetic paired audit, immutable files, SHA-256, TCB and patch coverage');
  console.log('PASS: static audit of synthetic G3PROBE5 metadata and eleven rejection cases (no guest execution)');
} finally {
  fs.rmSync(dir,{recursive:true,force:true});
}
