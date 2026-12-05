# 18: citation record          (branch: m18-citations)

## Needs
Nothing (host only, web research; never uses the QNX guest).

## Goal
A record, one entry per citation, of where each source was checked and what it was checked for,
so the README cites only what was actually confirmed. This answers the m15 review's Low finding
and the plan's rule that Brenner's citations are checked before the README cites them.

## Read first
- `agents/review/m15-m1-followups-ca5365f.md` (the Low finding)
- `lib/focus/focus.c` ("Sources" comment and each metric's source line), `tools/neighbour_check.py`
  (its Brenner source)
- docs/plan.md: "Measurements" (the Brenner paragraph), "The frame period T is 1/30 s"
- docs/notes/decisions.md: "The focus metrics"
- docs/notes/stop-and-go.md, flowb-method.md, camera-and-stage.md (their sources)

## Build
- `docs/notes/citations.md` (this task may create it). It has one entry per source cited
  anywhere in the files above. Each entry gives:
  - **Citation:** as the repo writes it.
  - **Record checked:** a DOI, publisher page, arXiv ID with version, or library catalogue URL.
  - **Matched:** which of authors, title, venue, volume, pages and year matched the record, and
    any that differed.
  - **Read:** full text, abstract only, or record only.
  - **Supports:** each claim the repo uses the source for, quoted from the repo, then one of
    CONFIRMED (with a page or section), NOT FOUND, or NOT CHECKABLE (paywalled, abstract only).
  - Quotes from sources are under 15 words, one per source; everything else is paraphrased.
- The claims that must be checked:
  - **Costa et al. 2019:** Brenner best of nine focus functions on malaria thick-smear stacks.
  - **Qiu et al. 2013:** Brenner recommended for blood scanning.
  - **Each metric's formula in `lib/focus/focus.c`:** matches its source's text (the m15 comment
    says this was not yet checked).
  - **Knapper et al. (arXiv 2109.06842):** the Laplacian formula on p. 5, eq. 1; backlash
    6.9 ± 1.0 µm.
  - **OpenFlexure merge request !106:** 30 fps default.
- `lib/focus/focus.c`: the "Sources" comment points to `docs/notes/citations.md`. If an entry
  finds a citation detail wrong, correct that comment line. These are comment changes only, no
  code change.

## Rules for this task
- Never mark a claim CONFIRMED from a search snippet, a secondary source or memory: only from
  the source's own text or record, with the page or section.
- No code changes; `make test` must still pass.
- The only protected files changed are `docs/notes/citations.md` (new) and
  `agents/handoff/18.md`.

## David decides
- Any claim that ends NOT FOUND or NOT CHECKABLE and is used for Brenner: whether the README
  drops that citation or words it more weakly. List them in the handoff.

## Done when
- [ ] Every source cited in the files under "Read first" has an entry, and the handoff lists the
      grep used to find them.
- [ ] Every entry has a record checked (a URL or ID) and a Read level.
- [ ] Each claim listed under Build has a CONFIRMED, NOT FOUND or NOT CHECKABLE line with its
      reason.
- [ ] The `focus.c` "Sources" comment points to `docs/notes/citations.md`.
- [ ] `make test` passes with 0 warnings.
