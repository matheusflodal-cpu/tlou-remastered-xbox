// SPDX-License-Identifier: GPL-2.0-or-later
// Independently check the names in import_names.inc. A matching digest
// establishes the symbol spelling, not its library, signature or execution.
const assert = require('node:assert/strict');
const crypto = require('node:crypto');
const fs = require('node:fs');
const path = require('node:path');

// Orbis NID scheme, also documented in Rufidj/ps5link-sdk linker/nid.{h,c}.
// The library suffix is separate from the hashed name.
function nid(symbol) {
  const suffix = Buffer.from('518d64a635ded8c1e6b039b1c3e55230', 'hex');
  const hash = crypto.createHash('sha1').update(symbol).update(suffix).digest();
  return hash.subarray(0,8).reverse().toString('base64').slice(0,11).replaceAll('/','-');
}

const source = fs.readFileSync(path.join(__dirname,'../../gow3_pc/src/import_names.inc'),'utf8');
const symbols = new Map();
for (const line of source.split(/\r?\n/)) {
  if (!line.trimStart().startsWith('{')) continue;
  const row = line.match(/^\s*\{"([^"#]+)#([^"]+)","([^"]+)"\},\s*$/);
  assert(row, 'Malformed import row ' + line);
  const [,id,lib,name] = row;
  const key = id + '#' + lib;
  // The table labels this implementation with the public wrapper name.
  const symbol = key==='hVYD7Ou2pCQ#libSceFiber' && name==='sceFiberInitialize'
    ? '_sceFiberInitializeImpl' : name;
  if (symbols.has(key)) assert.equal(symbols.get(key),symbol,key);
  assert.equal(nid(symbol),id,key+' '+symbol);
  symbols.set(key,symbol);
}
assert.equal(symbols.get('p5EcQeEeJAE#libkernel'),'_sceKernelRtldSetApplicationHeapAPI');
assert.equal(symbols.get('NWtTN10cJzE#libSceLibcInternalExt'),'sceLibcHeapGetTraceInfo');
console.log('PASS: '+symbols.size+' unique scoped NIDs verified');

if (process.argv[2]) {
  const log = fs.readFileSync(process.argv[2],'utf8');
  const pending = new Map();
  for (const [,index,key] of log.matchAll(/^Pending import \[(\d+)\]: (\S+)/gm)) {
    assert(!pending.has(+index),'Duplicate pending index '+index);
    pending.set(+index,key);
  }
  assert.equal(pending.size,553);
  for (const [index,symbol,lib='libkernel'] of [
    [74,'sceKernelUtimes'],[86,'sceRtcGetCurrentClockLocalTime','libSceRtc'],
    [194,'sceRtcFormatRFC2822','libSceRtc'],[196,'sceRtcParseDateTime','libSceRtc'],
    [208,'scePngDecParseHeader','libScePngDec'],
    [211,'sceRtcGetCurrentTick','libSceRtc'],[195,'sceRtcGetCurrentNetworkTick','libSceRtc'],
    [87,'sceRtcGetTime_t','libSceRtc'],[197,'sceRtcSetTick','libSceRtc'],
    [212,'sceRtcTickAddSeconds','libSceRtc'],[652,'sceKernelConvertUtcToLocaltime'],
    [659,'sceKernelConvertLocaltimeToUtc'],[673,'sceLibcHeapGetTraceInfo','libSceLibcInternalExt'],[683,'getrusage'],
    // DiscMap spellings from shadPS4 547a7f54, src/core/libraries/disc_map/disc_map.cpp.
    // Verify each hash from the actual symbol rather than decoding a numeric placeholder.
    [273,'sceDiscMapIsRequestOnHDD','libSceDiscMap'],
    [450,'sceDiscMapRequestToBlockRange','libSceDiscMap'],
    [704,'sceDiscMapRequestToBlockRangeWithoutBitmap','libSceDiscMap'],
    [651,'_exit'],[669,'sceKernelInternalMemoryGetModuleSegmentInfo'],
    [228,'sceNetInetNtop','libSceNet'],[264,'inet_pton','libScePosix'],
    [318,'sceNetHtonll','libSceNet'],[319,'sceNetNtohll','libSceNet'],
    [432,'sceNetErrnoLoc','libSceNet'],[476,'sceNetHtonl','libSceNet'],
    [477,'sceNetHtons','libSceNet'],[478,'sceNetInetPton','libSceNet'],
    [479,'sceNetNtohl','libSceNet'],[480,'sceNetNtohs','libSceNet'],
    [685,'__elf_phdr_match_addr'],[687,'sceKernelGetModuleInfoFromAddr'],
    [688,'_sigprocmask'],[694,'sigprocmask'],[697,'sigfillset']]) {
    assert.equal(pending.get(index),nid(symbol)+'#'+lib,'v57 index '+index);
    const lookup=lib==='libScePosix' ? nid(symbol)+'#libkernel' : pending.get(index);
    assert.equal(symbols.get(lookup),symbol);
  }
  // Mirror import_symbols.inc only for symbol identification. A digest
  // match never grants the packaged resolver a new function or a data slot.
  let aliases=0;
  for (const [index,key] of pending) {
    if (symbols.has(key)) continue;
    const posix=key.match(/^([A-Za-z0-9+-]{11})#libScePosix$/);
    const symbol=posix && symbols.get(posix[1]+'#libkernel');
    assert(symbol,'Unidentified v57 symbol at '+index);
    assert.equal(nid(symbol)+'#libScePosix',key,'POSIX name at '+index);
    ++aliases;
  }
  assert.equal(aliases,39);
  const verified=pending.size;
  console.log('v57 POSIX aliases verified: '+aliases);
  console.log('v57 pending imports with verified symbol names: '+verified+'/'+pending.size+' (name identification only)');
}
