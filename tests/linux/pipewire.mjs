// SPDX-License-Identifier: AGPL-3.0-only
// Run the tests against a private PipeWire server with virtual devices only.
// It has its own runtime folder, no hardware monitors and no saved state. The
// user's audio session is never contacted.
import { spawn } from 'node:child_process';
import { mkdtemp, mkdir, rm, writeFile, access } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { setTimeout as delay } from 'node:timers/promises';

// CMake places this file next to the only two executables it may start.
const desktop = process.argv[2] === '--desktop';
const command = fileURLToPath(new URL(desktop ? 'fw_desktop_tests' : 'fw_pipewire_tests',import.meta.url));
// Full checks once, then sound at the cycle lengths and rates of other setups.
const setups = [{quantum:512,rate:48000,args:[]},{quantum:128,rate:48000,args:['mixing']},
  {quantum:2048,rate:48000,args:['mixing']},{quantum:1024,rate:44100,args:['mixing']}];
async function run({quantum,rate,args}) {
const root = await mkdtemp(join(tmpdir(),'fw-pw-'));
const folder = async name => { const path = join(root,name); await mkdir(path,{mode:0o700}); return path; };
const [runtime,config,state] = [await folder('run'),await folder('config'),await folder('state')];
const device = (name,title,media) => `{ factory = adapter args = {
  factory.name = support.null-audio-sink node.name = "${name}" node.description = "${title}"
  media.class = ${media} object.linger = true audio.position = [ FL FR ] monitor.channel-volumes = false } }`;
await writeFile(join(root,'server.conf'),`
context.properties = { core.daemon = true core.name = pipewire-0 support.dbus = false
  default.clock.rate = ${rate} default.clock.quantum = ${quantum}
  default.clock.min-quantum = ${quantum} default.clock.max-quantum = ${quantum} }
context.spa-libs = { audio.convert.* = audioconvert/libspa-audioconvert
  audio.adapt = audioconvert/libspa-audioconvert support.* = support/libspa-support }
context.modules = [
  { name = libpipewire-module-protocol-native } { name = libpipewire-module-metadata }
  { name = libpipewire-module-spa-node-factory } { name = libpipewire-module-client-node }
  { name = libpipewire-module-access } { name = libpipewire-module-adapter }
  { name = libpipewire-module-link-factory } { name = libpipewire-module-session-manager } ]
context.objects = [
  { factory = metadata args = { metadata.name = default } }
  { factory = spa-node-factory args = { factory.name = support.node.driver node.name = Dummy-Driver
    node.group = pipewire.dummy priority.driver = 20000 } }
  ${device('fw-test-a','Test headphones','Audio/Sink')}
  ${device('fw-test-b','Test cable','Audio/Sink')}
]`);
// A bus without any services. The window test adds a simulated desktop portal.
const bus = join(runtime,'bus');
await writeFile(join(root,'bus.conf'),`<busconfig><type>session</type><listen>unix:path=${bus}</listen>
  <policy context="default"><allow send_destination="*"/>
    <allow receive_sender="*"/><allow own="*"/></policy></busconfig>`);
const env = {...process.env,XDG_RUNTIME_DIR:runtime,PIPEWIRE_RUNTIME_DIR:runtime,XDG_CONFIG_HOME:config,
  XDG_STATE_HOME:state,XDG_DATA_HOME:state,XDG_CACHE_HOME:state,FW_SYNTHETIC_PIPEWIRE:runtime,
  DBUS_SESSION_BUS_ADDRESS:'unix:path='+join(runtime,'none'),DBUS_SYSTEM_BUS_ADDRESS:'unix:path='+join(runtime,'none')};
delete env.PIPEWIRE_REMOTE;
await mkdir(join(config,'wireplumber','wireplumber.conf.d'),{recursive:true});
await writeFile(join(config,'wireplumber','wireplumber.conf.d','50-synthetic.conf'),
  'wireplumber.profiles = { synthetic = { inherits = [ policy, mixin.systemwide-session, mixin.stateless ] } }');

const children = [];
let log = '', report = '';
const start = (file,options) => {
  const child = spawn(file,options,{env,stdio:['ignore','pipe','pipe']});
  for (const stream of [child.stdout,child.stderr]) stream.on('data',data=>{ log += data; });
  child.on('error',error=>{ log += error.message; });
  children.push(child);
  return child;
};
let code = 1;
try {
  start('pipewire',['-c',join(root,'server.conf')]);
  for (let i=0; ; ++i) {
    try { await access(join(runtime,'pipewire-0')); break; } catch { if (i>100) throw Error('Server did not start'); }
    await delay(50);
  }
  start('wireplumber',['-p','synthetic']);
  await delay(700);
  if (children.some(child=>child.exitCode !== null)) throw Error('A synthetic service stopped');
  if (desktop) {
    start('dbus-daemon',['--nofork','--config-file='+join(root,'bus.conf')]);
    env.DBUS_SESSION_BUS_ADDRESS = 'unix:path='+bus;
    for (let i=0; ; ++i) {
      try { await access(bus); break; } catch { if (i>100) throw Error('Private bus did not start'); }
      await delay(50);
    }
  }
  const test = spawn(command,args,{env,stdio:['ignore','pipe','pipe']});
  for (const stream of [test.stdout,test.stderr]) stream.on('data',data=>{ report += data; });
  code = await new Promise((resolve,reject)=>{ test.on('close',value=>resolve(value ?? 1)); test.on('error',reject); });
} catch (error) { console.error(error.message); }
finally {
  for (const child of children.reverse()) child.kill('SIGTERM');
  await delay(200);
  for (const child of children) if (child.exitCode === null && child.signalCode === null) child.kill('SIGKILL');
  console.log('Cycle '+quantum+' at '+rate+' Hz\n'+report);
  if (code) console.error(log.slice(-4000));
  await rm(root,{recursive:true,force:true});
}
return code;
}
// Each setup has its own server, so they can run together.
const codes = await Promise.all((desktop ? [{...setups[0]}] : setups).map(run));
process.exitCode = codes.find(Boolean) ?? 0;
