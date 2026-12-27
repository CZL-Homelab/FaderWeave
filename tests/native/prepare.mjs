// SPDX-License-Identifier: AGPL-3.0-only
// Prepare a disposable *export*, never a checkout or an installed copy of Hydra.
import { readFileSync, writeFileSync, existsSync, mkdirSync, realpathSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import { join, resolve } from 'node:path';

const root = fileURLToPath(new URL('../../.private/hydra/', import.meta.url));
if (existsSync(join(root, '.git')) || realpathSync(root) !== resolve(root)) {
  throw Error('Use a disposable export in .private/hydra.');
}
const edit = (file, pattern, replacement) => {
  const path = join(root, file);
  const source = readFileSync(path, 'utf8').replaceAll('\r\n', '\n');
  if (!pattern.test(source)) throw Error('Unexpected upstream source or already prepared: ' + file);
  writeFileSync(path, source.replace(pattern, replacement));
};

// Redirect log, media and dashboard storage. Eliminate system device enumeration and binding.
edit('src/Common.h', /juce::File::getSpecialLocation \(juce::File::userApplicationDataDirectory\)\.getChildFile \("HydraMixer"\)/,
  'juce::File::getCurrentWorkingDirectory().getChildFile ("synthetic-profile")');
edit('src/engine/Engine.cpp', /    types\.add \(juce::AudioIODeviceType::createAudioIODeviceType_ASIO[\s\S]*?    rescanDevices\(\);/,
  '    // FaderWeave test: no device types or scan.');
edit('src/engine/Engine.cpp', /void Engine::rebuildGraph\(\)\s*\{/, '$&\n    return; // FaderWeave test: no IO.');
edit('src/engine/Engine.h', /    void processStrip \(InputStrip&/,
  '    friend struct FaderWeaveProbe;\n$&');

// Retain the pinned project's own list of engine modules and compiler flags.
mkdirSync(join(root, 'tests'), { recursive: true });
writeFileSync(join(root, 'tests', 'Probe.cpp'), readFileSync(new URL('Probe.cpp', import.meta.url)));
edit('CMakeLists.txt', /target_sources\(HydraTests PRIVATE tests\/DenoiserTest\.cpp .*?src\/engine\/PhoneCamera\.cpp/,
  'target_sources(HydraTests PRIVATE tests/Probe.cpp src/engine/PhoneCamera.cpp');
edit('CMakeLists.txt', /hydra_use_camera\(HydraTests\)/,
  'target_compile_definitions(HydraTests PRIVATE JUCE_APPLICATION_VERSION_STRING="${PROJECT_VERSION}")');
console.log('Offline probe prepared. Build only the HydraTests target.');
