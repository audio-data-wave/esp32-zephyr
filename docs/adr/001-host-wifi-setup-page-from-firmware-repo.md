# ADR-001: Host the WiFi setup page from the firmware repository

## Status

Proposed

## Date

2026-12-28

## Context

The IoT node receives its WiFi credentials over BLE from a static web page that uses Web Bluetooth.
The page must be served over HTTPS, and hosting should be free.

The page and the firmware share a GATT contract: the service and characteristic UUIDs, the byte limits,
the connect command and the status texts. Each side keeps its own copy, one in JavaScript and one in C.
If the copies differ, setup can fail.

The firmware source code is public regardless of where the page is hosted. GitHub Pages is free for
public repositories.

## Decision

Keep the page in this repository, in `wifi-setup-webpage/`, and publish it with GitHub Pages through
the GitHub Actions workflow `.github/workflows/wifi-setup-webpage.yml`.

The workflow uploads only `wifi-setup-webpage/`, so the firmware source is not part of the site.

## Alternatives considered

### Separate public repository for the page

- Pros: independent history and releases, a shorter URL, and simple branch-based publishing without a
  workflow.
- Cons: a GATT change needs two coordinated changes in two repositories. One can be merged without the
  other, and no single review shows both sides.
- Rejected: its main benefit would be keeping the firmware source private, which does not apply here.
  The remaining benefits do not outweigh the risk of GATT drift.

### Same repository, branch-based GitHub Pages

- Pros: no workflow to maintain.
- Cons: it can serve only the repository root or `/docs`. The root would publish the firmware source as
  part of the site, and `/docs` would mix the page with project documentation.
- Rejected: the workflow is a small cost for publishing exactly one folder.

## Consequences

- A GATT change can update the firmware, the page and the protocol description in one pull request.
- Drift becomes easier to notice, but it is not prevented. No automated check compares the two copies.
- A deployed page can still be newer than the firmware on a node that has not been updated. Changes to
  the GATT contract must stay backward compatible, or those nodes need new firmware first.
- The repository must stay public, or move to a paid GitHub plan, for Pages to keep working.
- A repository has one GitHub Pages site. Any other page published from here must share it.
- The page URL contains the repository name, so renaming the repository changes the URL.

## When to revisit

- The repository needs to become private.
- Firmware from other repositories starts using the same page.
