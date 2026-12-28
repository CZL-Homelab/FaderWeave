// SPDX-License-Identifier: AGPL-3.0-only
// Dedicated CLI entry point. Importing the launcher library has no side effects.
import { createInterface } from 'node:readline/promises';
import { setup, SetupCancelled, configuration, launch } from './remote-launcher.mjs';

async function options() {
  const args=process.argv.slice(2);
  if (args.length!==1 || args[0]!=='--setup') return args;
  const terminal=createInterface({input:process.stdin,output:process.stdout});
  try { return await setup(question=>terminal.question(question)); }
  finally { terminal.close(); }
}

try {
  const config=configuration(await options());
  const session=launch(config);
  process.once('SIGINT',session.disconnect);
  process.once('SIGTERM',session.disconnect);
  console.log('Studio controls are off. Start mixing or rehearse, then open Phone in Studio.');
  process.exitCode=await session.done;
  if (process.exitCode===6) console.error('Exit the existing Studio instance before launching with remote support.');
  else if (process.exitCode) console.error('Studio could not open its control channel.');
} catch (error) {
  if (!(error instanceof SetupCancelled)) {
    console.error('Check the build, interface, certificate, private key and port. See docs/remote.md.');
    process.exitCode=1;
  }
}
