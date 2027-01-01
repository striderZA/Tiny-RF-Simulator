#pragma once

// Container format constants (TRS-99 follow-up 4) — the single source of
// truth for the manifest ladder, shared by ContainerProjectStore, which
// writes and validates containers, and the read-only Git History viewer,
// which must refuse exactly the files the store refuses. constexpr implies
// internal linkage, so the header exports no symbols.
//
// The manifest's version is independent of the document's version. Read 3–7:
// v3 embeds requirements and budget; v4 splits those sections; v5 adds flow
// references; v6 requires measured DSA asset support; v7 adds the optional
// frequency_plan section. Projects without that section still write v5 (ideal)
// or v6 (measured) so older readers can open them without a downgrade; a
// project carrying frequency_plan writes v7 so earlier builds refuse it instead
// of silently dropping the section.
constexpr const char *kContainerFormat = "rf-simulator-project";
constexpr int kContainerFlowVersion = 5;
constexpr int kContainerMeasuredVersion = 6;
constexpr int kContainerPlannerVersion = 7;
constexpr int kContainerVersion = kContainerPlannerVersion;
constexpr int kContainerOldestReadableVersion = 3;

// Per-graph parts (TRS-99 follow-up 5): one file per record under the
// sidecar's graphs/ directory, named by its stable id. The part header is
// an exact-match gate — a reader refuses a part version it does not know,
// the same honesty rule as the container ladder.
constexpr const char *kGraphPartFormat = "rf-simulator-graph";
constexpr int kGraphPartVersion = 1;
