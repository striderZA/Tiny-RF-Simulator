#pragma once

// Container format constants (TRS-99 follow-up 4) — the single source of
// truth for the manifest ladder, shared by ContainerProjectStore, which
// writes and validates containers, and the read-only Git History viewer,
// which must refuse exactly the files the store refuses. constexpr implies
// internal linkage, so the header exports no symbols.
//
// The manifest keeps an integer kContainerVersion at the root, and every
// build refuses a version it does not know before restoring anything; a
// reader discriminates on `format` first and never feeds a manifest to
// fromJson() (whose own version gate stays at the document versions 1|2).
//
// Container format version. Version 3 is the pre-follow-up-6 schema — the
// published v0.34.5 writes and reads exactly it; version 4 adds the
// receiver-requirements and RF-budget section entries; version 5 adds the
// test-flow reference list (`flows[]`). The ladder keeps every published
// reader honest: a build whose format version is below a file's refuses
// that file at its gate before touching anything, so v0.34.5 never loads a
// section-split container and can never drop its section entries, a
// pre-flows build (version 4) never drops `flows`, while this build reads
// all three versions (a version-3 container carries its sections inside
// document.json, a version-4 one has no flows).
constexpr const char *kContainerFormat = "rf-simulator-project";
constexpr int kContainerVersion = 5;
constexpr int kContainerOldestReadableVersion = 3;

// Per-graph parts (TRS-99 follow-up 5): one file per record under the
// sidecar's graphs/ directory, named by its stable id. The part header is
// an exact-match gate — a reader refuses a part version it does not know,
// the same honesty rule as the container ladder.
constexpr const char *kGraphPartFormat = "rf-simulator-graph";
constexpr int kGraphPartVersion = 1;
