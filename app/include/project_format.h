#pragma once

// Container format constants (TRS-99 follow-up 4) — the single source of
// truth for the manifest ladder, shared by ContainerProjectStore, which
// writes and validates containers, and the read-only Git History viewer,
// which must refuse exactly the files the store refuses. constexpr implies
// internal linkage, so the header exports no symbols.
//
// The manifest's version is independent of the document's version. Read 3–6:
// v3 embeds requirements and budget; v4 splits those sections; v5 adds flow
// references; v6 requires measured DSA asset support. Ideal projects still
// write v5 so a v5 reader can open them without a downgrade.
constexpr const char *kContainerFormat = "rf-simulator-project";
constexpr int kContainerFlowVersion = 5;
constexpr int kContainerVersion = 6;
constexpr int kContainerOldestReadableVersion = 3;

// Per-graph parts (TRS-99 follow-up 5): one file per record under the
// sidecar's graphs/ directory, named by its stable id. The part header is
// an exact-match gate — a reader refuses a part version it does not know,
// the same honesty rule as the container ladder.
constexpr const char *kGraphPartFormat = "rf-simulator-graph";
constexpr int kGraphPartVersion = 1;
