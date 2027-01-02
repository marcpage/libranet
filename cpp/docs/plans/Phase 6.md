# Libranet C++ Implementation Plan — Phase 6

Version 0.1 • November 2026

---

## 1. Purpose

This document plans adding content from the pages. A person signed in on a C++
node, in a browser on its machine, puts their own files into the network
through the applications it serves, as on a Python node: importing a movie
from a folder, adding photos, and keeping a series to watch offline.

It is shown on a network of Python nodes and a C++ node. A video on the C++
node's machine is imported from the C++ node's `/movie`, and then plays on a
Python node.

What it takes:

- The folders offered to local clients, set in the node's settings, and
  importing a file from them, `/data/directory` and `/data/imports`
  ([HTTP API §12.2](../../../docs/specs/HttpApi.md#122-local-files)). Only a
  trusted application reaches them, so this needs the trust that
  [Phase 4](Phase%204.md) lets an operator give.
- Making and changing bundles, `/data/bundles`
  ([§12.3](../../../docs/specs/HttpApi.md#123-making-and-changing-bundles)).
  Storing one whose JSON a page wrote comes in [Phase 5](Phase%205.md).
- Keeping content offline, `/data/archives`
  ([§12.4](../../../docs/specs/HttpApi.md#124-keeping-content-offline)).

The pages offer all of this only to someone signed in, which comes before it,
in [Phase 5](Phase%205.md). Making a bundle of a zip, which §12.3 describes
too, comes in [Phase 10](Phase%2010.md), since only the Chaos page sends one.
An application's store, `/data/store`, comes in [Phase 3](Phase%203.md),
since the movie application lists the collections it names.

The Python node built the same in
[Phase 3](../../../python/docs/plans/Phase%203.md) Steps 68, 69, and 72,
and kept content offline outside its plans, from #422. Its issues are in the
GitHub **C++ Phase 6 - Adding content from the pages** milestone.
