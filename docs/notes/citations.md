# Citation record

One entry per source cited in `lib/focus/focus.c`, `tools/neighbour_check.py`, `docs/plan.md`
("Measurements", "The frame period T is 1/30 s"), `docs/notes/decisions.md` ("The focus
metrics"), `docs/notes/stop-and-go.md`, `flowb-method.md` and `camera-and-stage.md`. Written in
task 18 (m18), checked on 2026-12-06.

How to read an entry:

- **Record checked:** the record actually fetched and compared, by URL or ID.
- **Read:** full text, abstract only, or record only.
- **Supports:** each claim the repo uses the source for, quoted from the repo, then:
  - **CONFIRMED**: seen in the source's own text or record, at the page or section given.
  - **NOT FOUND**: the source's own text was read and does not say this. Where it says
    something different, the entry says what.
  - **NOT CHECKABLE**: the source's own text could not be read (paywalled, blocked to
    scripts, or abstract only), so the claim was neither confirmed nor ruled out.
- A search snippet, a secondary source (including machine summaries) or memory never counts as
  CONFIRMED. Where one was seen, it is noted as background only.

Access notes, as facts: Wiley (Sun 2004), SAGE (Brenner 1976), UC3M e-archivo (Santos 1997) and
DTIC (Tenenbaum 1970) answered 403 Forbidden to both curl and the web-fetch tool. Springer
(Krotkov 1987/88, Costa 2019) sent a JavaScript challenge to curl and a sign-in redirect to the
web-fetch tool. The PMC PDF of Qiu 2013 sent a JavaScript challenge to curl and a "Preparing to
download" page to the web-fetch tool, and PMC's HTML page for it holds only the abstract.
Using a headless browser to get past the PMC challenge was refused by the session's permission
check, so it was not done. DBLP sent a bot challenge.

## Summary of the claims the task names

| Claim | Status |
| --- | --- |
| Costa et al. 2019: Brenner best of nine focus functions on malaria thick-smear stacks | NOT CHECKABLE (paywalled; no abstract readable) |
| Qiu et al. 2013: Brenner recommended for blood scanning | NOT FOUND, and the abstract says otherwise: Brenner best for **bone marrow**, threshold pixel counting for **blood** |
| Brenner formula in `focus.c` matches its source | NOT CHECKABLE (Brenner 1976, Sun 2004 and Santos 1997 all unreadable) |
| Tenengrad formula in `focus.c` matches its source | NOT CHECKABLE (Tenenbaum 1970, Krotkov 1987/88 and Sun 2004 all unreadable) |
| Laplacian formula in `focus.c` matches Knapper et al. p. 5, eq. 1 | CONFIRMED (arXiv v2, p. 5, eq. 1); edge handling not stated there, as `focus.c` already says |
| Normalised variance formula in `focus.c` matches Groen 1985 | NOT FOUND: Groen divides the variance by the **squared** mean (p. 85); `focus.c` divides by the mean |
| Knapper et al.: backlash 6.9 ± 1.0 µm | CONFIRMED (arXiv v2, p. 7, Section 4) |
| OpenFlexure merge request !106: 30 fps default | CONFIRMED (merge request description, "Limit the stream framerate") |

---

## 1. Sun, Duthaler, Nelson 2004 ([Sun04])

- **Citation:** Y. Sun, S. Duthaler, B. J. Nelson, "Autofocusing in computer microscopy:
  selecting the optimal focus algorithm", Microscopy Research and Technique 65(3), 139-149, 2004.
  (`focus.c`; plan "Measurements", item 6, "Sun et al. criteria".)
- **Record checked:** Crossref, doi:10.1002/jemt.20118; PubMed 15605419 (via Europe PMC).
- **Matched:** authors, title, journal, volume 65, issue 3, pages 139-149, year 2004 (Crossref:
  October 2004). Nothing differed.
- **Read:** abstract only (PubMed). The full text is closed (publisher 403; Semantic Scholar marks
  it closed).
- **Supports:**
  - Brenner "as in [Sun04]" (`focus.c`): NOT CHECKABLE (full text not read).
  - Tenengrad "as in [Sun04]", and "[Sun04] also allows a threshold below which a gradient is not
    counted" (`focus.c`): NOT CHECKABLE.
  - Normalised variance "as in [Sun04]" (`focus.c`): NOT CHECKABLE.
  - A comparison of many focus algorithms with a ranking method (`focus.c`, "comparison papers";
    plan, "Sun et al. criteria"): CONFIRMED from the abstract (PubMed 15605419): 18 algorithms,
    a proposed ranking methodology. The criteria themselves are NOT CHECKABLE.
- **Quote:** "A ranking methodology is proposed" (abstract).

## 2. Groen, Young, Ligthart 1985 ([Groen85])

- **Citation:** F. C. A. Groen, I. T. Young, G. Ligthart, "A comparison of different focus
  functions for use in autofocus algorithms", Cytometry 6(2), 81-91, 1985. (`focus.c`.)
- **Record checked:** Crossref, doi:10.1002/cyto.990060202; full text from the TU Delft
  repository, <https://resolver.tudelft.nl/uuid:eea90eb5-1949-4038-b94c-85c73a54c017> (file
  `Young_1985_01.pdf`, 11 pages).
- **Matched:** authors, title, journal, volume 6, issue 2, pages 81-91, year 1985. Nothing differed.
- **Read:** full text.
- **Supports:**
  - Normalised variance, `focus.c`: "NV = (1 / (N * mu)) sum (I - mu)^2 ... Source: [Groen85]".
    NOT FOUND in this form. Groen's normalised variance (p. 85, function f_i, read from the page
    image) is the variance divided by the squared mean: m = 2 and c = A·ḡ² in their equation 3.
    `focus.c` divides by the mean once. Whether [Sun04] uses the divide-by-mean form is
    NOT CHECKABLE (entry 1).
  - Groen as one of "the comparison papers" behind the formulas (`focus.c`): CONFIRMED, p. 81
    abstract: 11 focus functions compared.
- **Quote:** "the variance divided by the squared mean" (p. 85).

## 3. Brenner et al. 1976

- **Citation:** J. F. Brenner et al., "An automated microscope for cytologic research: a
  preliminary evaluation", Journal of Histochemistry and Cytochemistry 24(1), 100-111, 1976
  (`focus.c`); "Brenner et al. 1976, ... J. Histochem. Cytochem. 24(1)" (`tools/neighbour_check.py`).
- **Record checked:** Crossref, doi:10.1177/24.1.1254907; PubMed 1254907 (via Europe PMC).
- **Matched:** first author Brenner (Crossref lists J F Brenner, B S Dew, J B Horton, T King,
  P W Neurath, W D Selles), title, journal, volume 24, issue 1, pages 100-111, year 1976.
  Crossref's title has no colon ("... research a preliminary evaluation"); the wording is the same.
- **Read:** abstract only. The abstract describes the system and does not mention a focus measure.
  The full text (marked free on Semantic Scholar) answered 403 to curl and the web-fetch tool.
- **Supports:**
  - Brenner gradient B = sum of (I(r, c+2) - I(r, c))^2, no threshold (`focus.c`,
    `neighbour_check.py`): NOT CHECKABLE.
- **Quote:** none (no text was read beyond an abstract that does not bear on the claim).

## 4. Tenenbaum 1970

- **Citation:** J. M. Tenenbaum, "Accommodation in computer vision", PhD thesis, Stanford, 1970
  (`focus.c`).
- **Record checked:** OpenAlex W1574971735 (<https://openalex.org/W1574971735>), which links DTIC
  AD0748565 (<https://apps.dtic.mil/sti/citations/AD0748565>). The DTIC page answered 403.
- **Matched:** title "Accommodation in computer vision", author Jay Martin Tenenbaum, type
  dissertation. **Differs:** OpenAlex gives the year as 1971; `focus.c` says 1970. Institution
  (Stanford) not shown in the OpenAlex record. Not corrected in `focus.c`, because the DTIC
  record itself could not be read and OpenAlex is an index built by machine.
- **Read:** record only.
- **Supports:**
  - Tenengrad's origin (`focus.c`): NOT CHECKABLE.
- **Quote:** none.

## 5. Krotkov

- **Citation:** E. Krotkov, "Focusing", International Journal of Computer Vision 1(3), 223-237,
  1987 (`focus.c`, which also says "some indexes date Krotkov's paper 1988, but the issue is
  October 1987").
- **Record checked:** Crossref, doi:10.1007/BF00127822. Semantic Scholar lists the DBLP key
  `journals/ijcv/Krotkov88`.
- **Matched:** author, title, journal, volume 1, issue 3, pages 223-237. **Differs:** Crossref (the
  publisher's own deposit) gives October **1988** for both issued and print dates. No record read
  here supports 1987. The publisher page (Springer) could not be read.
- **Read:** record only.
- **Supports:**
  - Tenengrad as in Krotkov (`focus.c`): NOT CHECKABLE.
  - "the issue is October 1987": NOT FOUND in the publisher's Crossref record, which says October
    1988. `focus.c` is corrected to 1988 (comment only).
- **Quote:** none.

## 6. Knapper et al. 2021/2022

- **Citation:** J. Knapper, J. T. Collins, J. Stirling, S. McDermott, W. Wadsworth, R. Bowman,
  "Fast, high-precision autofocus on a motorised microscope: Automating blood sample imaging on
  the OpenFlexure Microscope", Journal of Microscopy 285 (2022) 29-39, published online 2021,
  doi:10.1111/jmi.13064; read as arXiv:2109.06842v2 (`focus.c`, `stop-and-go.md`,
  `camera-and-stage.md`, `decisions.md`).
- **Record checked:** Crossref, doi:10.1111/jmi.13064; arXiv abstract page and PDF,
  <https://arxiv.org/abs/2109.06842v2> (v1 14 Sep 2021, v2 15 Sep 2021); Europe PMC record
  PMID 34625963.
- **Matched:** all six authors (Crossref gives Richard W. Bowman), title, journal, volume 285,
  issue 1, pages 29-39, print January 2022, online 14 November 2021. The arXiv v2 title differs in
  form only: "Fast, high precision autofocus ... automating blood sample imaging ..." (no hyphen,
  lower-case "automating"). Europe PMC marks the journal version not open access, as
  `stop-and-go.md` says.
- **Read:** full text of arXiv v2 (14 pages). The journal version was not read.
- **Supports:**
  - Laplacian: grey conversion, 3 × 3 kernel 0 1 0 / 1 −4 1 / 0 1 0, result squared and averaged
    over the image (`focus.c`; `decisions.md`, "squared and averaged, no mean subtracted"):
    CONFIRMED, p. 5, eq. 1 and the sentence after it. The paper does not say how edge pixels are
    handled; `focus.c` already marks its choice as an ASSUMPTION.
  - Backlash 6.9 ± 1.0 µm in z (`stop-and-go.md`): CONFIRMED, p. 7, Section 4. It is stated as
    the z equivalent of a measured average backlash of 137 ± 19 steps.
  - z step 50 ± 2 nm per half-step (`stop-and-go.md`, `camera-and-stage.md`): CONFIRMED, p. 7.
  - 7-image Laplacian stack, 14.9 s mean, 1.0 s standard deviation over 10 trials
    (`stop-and-go.md`): CONFIRMED, p. 5.
  - Sweep range "typically 100 µm" (`stop-and-go.md`): CONFIRMED, p. 5.
  - The other page-cited facts in `stop-and-go.md` (pp. 4, 6, 8, 11, 12) were not re-checked
    one by one in this task.
- **Quote:** "squared and averaged over the image to give an image sharpness score" (p. 5).

## 7. Santos et al. 1997

- **Citation:** "Santos et al. 1997 (J. Microscopy 188(3))", the form of Brenner used in
  `tools/neighbour_check.py`.
- **Record checked:** Crossref, doi:10.1046/j.1365-2818.1997.2630819.x; PubMed 9450330 (via Europe
  PMC). Open copy listed at <http://hdl.handle.net/10016/14539> (UC3M), which answered 403.
- **Matched:** first author A. Santos, journal, volume 188, issue 3, year 1997 (Crossref: December
  1997). Title "Evaluation of autofocus functions in molecular cytogenetic analysis", pages
  264-272; the repo gives neither, so nothing differed.
- **Read:** abstract only. The abstract names 13 functions and does not mention Brenner.
- **Supports:**
  - The Brenner form in `neighbour_check.py` is "the form given by Santos et al. 1997": NOT
    CHECKABLE.
- **Quote:** "Thirteen functions have been evaluated" (abstract).

## 8. Costa et al. 2019

- **Citation:** "Costa et al. 2019 for malaria thick smears" (plan, "Measurements"; from the
  handover's metric table).
- **Record checked:** Crossref, doi:10.1007/978-981-13-2517-5_36: M. G. F. Costa,
  L. N. A. Almeida, F. B. Guimarães, M. G. V. Barbosa, M. M. Ogusku, J. P. G. F. Costa,
  C. F. F. Costa Filho, "First Step of Automated Malaria Diagnosis: Evaluation of Focus Functions
  in Thick Blood Smear Images", XXVI Brazilian Congress on Biomedical Engineering, IFMBE
  Proceedings, Springer Singapore, pp. 231-237, 2019.
- **Matched:** first author Costa, year 2019, topic (malaria thick blood smears). The repo gives no
  title, venue or pages to compare.
- **Read:** record only. Springer redirected to a sign-in page; Crossref holds no abstract; Semantic
  Scholar marks it closed and says the publisher withheld the abstract.
- **Supports:**
  - "Brenner best of nine focus functions on malaria thick-smear stacks": NOT CHECKABLE. Background
    only, not evidence: Semantic Scholar's machine-written summary (TLDR) says nine focus
    functions were compared and Brenner was best in both experiments.
- **Quote:** none from the source.

## 9. Qiu et al. 2013

- **Citation:** "Qiu et al. 2013 for blood scanning" (plan, "Measurements"; from the handover).
- **Record checked:** Crossref, doi:10.1155/2013/412920 (Wiley/Hindawi); Europe PMC record PMID
  23629477, PMC3748595, which gives doi:10.3233/ACP-130077. Y. Qiu, X. Chen, Y. Li, W. R. Chen,
  B. Zheng, S. Li, H. Liu, "Evaluations of Auto-Focusing Methods under a Microscopic Imaging
  Modality for Metaphase Chromosome Image Analysis", Analytical Cellular Pathology 36(1-2),
  37-44, 2013.
- **Matched:** first author Qiu, year 2013. This is the only Qiu 2013 autofocus paper found in
  Crossref searches. The repo gives no title or venue, so the match to the handover's source is
  not certain.
- **Read:** abstract only (Crossref and PMC; the PDF could not be fetched).
- **Supports:**
  - "Brenner recommended for blood scanning": NOT FOUND. The abstract (Results) says Brenner and
    threshold pixel counting were the best methods for bone marrow and blood specimens
    respectively, so Brenner was best for bone marrow, not blood. The samples are metaphase
    chromosome images, not blood smears. The body text was not read.
- **Quote:** "from the bone marrow and blood specimens, respectively" (abstract).

## 10. OpenFlexure merge request !106

- **Citation:** merge request !106 on gitlab.com/openflexure/openflexure-microscope-server (plan,
  "The frame period T is 1/30 s"; `camera-and-stage.md`).
- **Record checked:** GitLab API, merge request 106,
  <https://gitlab.com/openflexure/openflexure-microscope-server/-/merge_requests/106>: "Better
  stream bitrate controls", author jtc42, merged 2020-12-09, merge commit `e6c63e2e`. Description
  and diff read.
- **Matched:** project, number, subject (stream bitrate controls).
- **Read:** full text (description and diff).
- **Supports:**
  - 30 fps is the default camera acquisition rate: CONFIRMED, description section "Limit the
    stream framerate". The diff's framerate menu labels 30 fps "Normal". The plan's quotation
    "by default, we use 30fps for camera acquisition" is not word for word: the merge request says
    "reducing the camera acquisition framerate. By default, we use 30fps."
  - "the same code sets the stream resolution to 832 × 624" (plan): NOT FOUND as worded. The merge
    request's diff offers 832 × 624 as the "Higher" option and 640 × 480 as "Normal", and the
    description speaks of reducing to 640 × 480. The default 832 × 624 is set in the server's
    `camera/pi.py` (entry 13), not in this merge request.
  - Detailed samples can exceed the bitrate limit so the GPU outputs incomplete frames (plan):
    CONFIRMED, description section "The problem".
- **Quote:** "By default, we use 30fps." (description).

## 11. OpenFlexure merge request !583

- **Citation:** frame-rate monitor "added by merge request !583" (`camera-and-stage.md`).
- **Record checked:** GitLab API, merge request 583: "Measure framerate", merged 2026-05-14.
- **Matched:** number and subject.
- **Read:** record only (title and state).
- **Supports:** that !583 added a frame-rate monitor: CONFIRMED from the title only. The cited line
  numbers were not re-checked.
- **Quote:** none.

## 12. OpenFlexure server v3 (tag v3.0.0-beta1)

- **Citation:** <https://gitlab.com/openflexure/openflexure-microscope-server>, tag
  `v3.0.0-beta1`, commit `4aa9ef70...` (`flowb-method.md`, `camera-and-stage.md`,
  `stop-and-go.md`); v3 branch tip `072f9fbb` (`flowb-method.md`).
- **Record checked:** GitLab API: the tag resolves to `4aa9ef70403b5e6fd9cd71712f937700947c2609`,
  committed 2026-08-24; `072f9fbb` resolves to `072f9fbbed46...`, committed 2026-12-02.
- **Matched:** commit hashes and dates.
- **Read:** spot-checked lines at the tag.
- **Supports:**
  - Fast autofocus default sweep 2000 steps, start "centre" (`flowb-method.md`): CONFIRMED,
    `things/autofocus.py` lines 493-494.
  - Settle time 0.05 s default (`stop-and-go.md`): CONFIRMED, `things/autofocus.py` line 72.
  - Scan workflows' autofocus range 1000 steps, 400 to 3000 (`flowb-method.md`): CONFIRMED,
    `things/scan_workflows.py` line 228.
  - The other line-cited facts in `flowb-method.md` and `camera-and-stage.md` were not re-checked
    in this task.
- **Quote:** none (GPL code; not quoted).

## 13. OpenFlexure server v2.11.0

- **Citation:** tag `v2.11.0` (commit `ac454237`), `openflexure_microscope/camera/pi.py` line 91
  sets the stream resolution to 832 × 624 (`camera-and-stage.md`).
- **Record checked:** GitLab API: the tag resolves to `ac45423739a3...`, committed 2023-04-12.
- **Matched:** commit hash.
- **Read:** spot-checked line.
- **Supports:** stream resolution 832 × 624: CONFIRMED, `camera/pi.py` line 91.
- **Quote:** none (GPL code; not quoted).

## 14. smart-stack (Knapper's code)

- **Citation:** <https://gitlab.com/jaknapper/smart-stack>, commit `66e73520...` (2022-06-13)
  (`stop-and-go.md`).
- **Record checked:** GitLab API: commit exists, committed 2022-06-13.
- **Matched:** hash and date.
- **Read:** spot-checked lines.
- **Supports:**
  - Settle time 1.5 s, initial sweep 3000 steps, second sweep 900, backlash 100, fit "chevy"
    (`stop-and-go.md` table): CONFIRMED, `smart_stack/ofm_extension.py` lines 239-247.
  - The `decisions_pi.py` lines in the table were not re-checked in this task.
- **Quote:** none (no licence; not quoted).

## 15. Sangaboard firmware

- **Citation:** <https://gitlab.com/openflexure/sangaboard/sangaboard-firmware>, commit
  `1657c416...` (2025-08-19); first commit `2f78522` (2021-05-21) (`camera-and-stage.md`).
- **Record checked:** GitLab API: both commits exist with those dates (`2f78522` is "Initial
  commit").
- **Matched:** hashes and dates.
- **Read:** spot-checked lines.
- **Supports:**
  - Default minimum step delay 1000 µs and default ramp time 0 (`camera-and-stage.md`):
    CONFIRMED, `src/modules/stage/stage.cpp` lines 56-67.
  - The other line-cited facts were not re-checked in this task.
- **Quote:** none.

## 16. Original Sangaboard repository

- **Citation:** <https://gitlab.com/bath_open_instrumentation_group/sangaboard>, commits
  `f6f854e3` (2021-08-20), `da8f428` (2017-06-19), `7fc6b4a` (2020-06-04) (`camera-and-stage.md`).
- **Record checked:** GitLab API: all three commits exist with those dates.
- **Matched:** hashes and dates.
- **Read:** spot-checked lines.
- **Supports:** the same two defaults: CONFIRMED, `arduino_code/sangaboard/sangaboard.ino` lines
  137-143 at `f6f854e3`.
- **Quote:** none.

## 17. pysangaboard 0.4.1

- **Citation:** the `sangaboard` Python package, version 0.4.1 from PyPI (`camera-and-stage.md`).
- **Record checked:** PyPI JSON API, <https://pypi.org/pypi/sangaboard/0.4.1/json>: name and
  version exist, with a wheel and an sdist.
- **Matched:** name and version.
- **Read:** record only.
- **Supports:** the help-text facts about step delay and ramp time: not re-checked in this task.
- **Quote:** none.

## 18. Picamera2 0.3.27

- **Citation:** Picamera2 0.3.27, `picamera2/picamera2.py` lines 798-800 (`camera-and-stage.md`).
- **Record checked:** PyPI source package `picamera2-0.3.27.tar.gz`.
- **Matched:** name and version.
- **Read:** spot-checked lines.
- **Supports:** the video configuration sets frame duration limits of 33,333 µs minimum and maximum
  unless the caller overrides them: CONFIRMED, lines 798-800. In that code they are set only when
  the camera reports both the noise-reduction and the frame-duration controls.
- **Quote:** none.

## 19. Raspberry Pi camera documentation

- **Citation:** camera software, "list-cameras"; source file
  `documentation/asciidoc/accessories/camera/rpicam-options-common.adoc` lines 41-54, commit
  `dca9d9ce` (2026-12-02) (`camera-and-stage.md`).
- **Record checked:** GitHub API: commit `dca9d9cedacc...` exists, committed 2026-12-02; the file
  read at that commit.
- **Matched:** hash and date.
- **Read:** the cited lines.
- **Supports:** IMX219 3280 × 2464 at 21.19 fps and IMX477 4056 × 3040 at 10.00 fps: CONFIRMED,
  lines 41-54.
- **Quote:** none.

## 20. z-step-measurements

- **Citation:** <https://gitlab.com/jaknapper/z-step-measurements>, commit `f7a3ffd7...`
  (2021-08-11), notebook `z_dist_measure/z_measure.ipynb` (`camera-and-stage.md`).
- **Record checked:** GitLab API: commit exists, committed 2021-08-11; notebook read at that commit.
- **Matched:** hash and date.
- **Read:** the stored output of cell 9; the rest not re-checked.
- **Supports:** average step 50.06 nm ± 1.51 nm: CONFIRMED, cell 9 output.
- **Quote:** "Average step size is 50.06+/-1.51 nanometers" (cell 9 output).
