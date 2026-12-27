// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Patrick Desjardins.
// https://github.com/MrDesjardins/audiorouter/blob/99a09a74e0ea999c924f3bdf6e5b5d71c09d1410/ui/src/graphView.ts
// Modified 2026-12-27 by FaderWeave contributors. Extracted relatedNodeIds and removed type annotations.
// See ../../LICENSES/GPL-3.0-only.txt and ../../THIRD_PARTY_NOTICES.md.

/** Returns the enabled upstream/downstream component for presentation highlighting. */
export function relatedNodeIds(session, selectedNodeId) {
  const neighbors = new Map();
  for (const node of session.nodes) neighbors.set(node.id, new Set());
  for (const edge of session.edges) {
    if (!edge.enabled) continue;
    neighbors.get(edge.sourceNode)?.add(edge.destinationNode);
    neighbors.get(edge.destinationNode)?.add(edge.sourceNode);
  }
  const result = new Set();
  if (!neighbors.has(selectedNodeId)) return result;
  const queue = [selectedNodeId];
  result.add(selectedNodeId);
  while (queue.length > 0) {
    const current = queue.shift();
    if (!current) continue;
    for (const neighbor of neighbors.get(current) ?? []) {
      if (result.has(neighbor)) continue;
      result.add(neighbor);
      queue.push(neighbor);
    }
  }
  return result;
}
