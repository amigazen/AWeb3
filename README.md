# AWebGo

This is **AWebGo 5.0alpha1**, an HTML5 web browser for Amiga.

AWebGo continues the classic AWeb APL open-source lineage with a new HTML5 document engine (**Go**), QuickJS for JavaScript, modern CSS3 layout, rich MediaTypes support and AmiHTTP stack based networking, suited to today’s high end AmigaOS 3.2 / 4.1 systems. 

## [amigazen project](http://www.amigazen.com)

*A web, suddenly*

*Forty years meditation*

*Minds awaken, free*

**amigazen project** is using modern software development tools and methods to update and rerelease classic Amiga open source software. Projects include AWebGo, a new Amiga Python 2, and the ToolKit project - a universal SDK for Amiga.

Key to the amigazen project approach is ensuring every project can be built with the same common set of development tools and configurations, so the ToolKit project was created to provide a standard configuration for Amiga development. All *amigazen project* releases will be guaranteed to build against the ToolKit standard so that anyone can download and begin contributing straightaway without having to tailor the toolchain for their own setup.

The original authors of the *AWeb* software are not affiliated with the amigazen project. This software is redistributed on terms described in the documentation, particularly the file LICENSE.md

The amigazen project philosophy is based on openness:

*Open* to anyone and everyone	- *Open* source and free for all	- *Open* your mind and create!

PRs for all projects are gratefully received at [GitHub](https://github.com/amigazen/). While the focus now is on classic 68k software, it is intended that all amigazen project releases can be ported to other Amiga-like systems including AROS and MorphOS where feasible.

## About AWebGo

AWeb was one of the most sophisticated web browsers ever released on the Amiga platform. The original author, Yvon Rozijn, kindly made AWeb 3.4 open source under the AWeb Public License in 2003. amigazen project updated and released that code as **AWeb 3.6** against NDK 3.2, ReAction, Roadshow, and AmiSSL.

**AWebGo** is the next major update of AWeb, a new browser engine for a new set of standards - HTML5. 

Headline capabilities in AWebGo:

- **HTML5-oriented parsing and layout** via amigazen project's  _Go_  HTML5 engine (sectioning elements, modern CSS cascade, `@media` / `@supports`, flexbox, grid, and more)
- **QuickJS** as the default JavaScript engine for _Go_ documents (with classic **AWebJS** still selectable), including DOM Level 2-style APIs needed by real pages and Acid3-oriented harnesses
- **Modern, highly optimised CSS support** shared palette painting, stylesheet hold for first paint, document-order `<link>` cascade, UTF-8 text with TTEngine used for modern fonts
- **Optimized disk cache** new disk caching algorithm automatically tunes itself based on whether FFS, PFS or SFS is used, in all cases minimising disk thrashing and risk of invalidation
- **AmiHTTP** HTTP/HTTPS stack, disk cache suited to AWEB4, fetch priority (HTML → CSS → scripts → images), and native Techaro Anubis challenge solving without JS
- **AmiSSL / AmiTLS** Via AmiHTTP
- **mediatypes.library** picture decode path, SVG plugin layout-box scaling, optional WebAssembly JS façade when `awebwasm.aweblib` is present
- **WebAssembly** - 

AWebGo still targets AmigaOS 3.2 and AmigaOS 4.1 (68k), SAS/C + smake, and ToolKit-standard SDKs.

## HTML Standards Support

AWebGo has all the features of AWeb 3.6 **and** additionally supports many modern HTML5 features the _Go_ engine.

- **HTML 2.0**: Full support for the official HTML 2.0 standard
- **HTML 3.2**: Full support (W3C Recommendation from 1996)
- **HTML 4.01 / XHTML 1.0/1.1**: Broad support, including XHTML-MP parsing with DOCTYPE/XML detection, self-closing tags, and CDATA
- **HTML5**: Recognised sectioning and semantic elements, modern void/rawtext rules, and progressive CSS/JS behaviour expected by contemporary markup 

### HTML Element Support (foundation + HTML5)

| Element | Support | Notes |
|---------|---------|-------|
| **Document Structure** | | |
| `HTML`, `HEAD`, `BODY` | ✅ Full | Standard document structure |
| `TITLE`, `BASE`, `ISINDEX` | ✅ Full | Document metadata |
| `META`, `LINK` | ✅ Full | Meta information and stylesheets/scripts |
| **HTML5 sectioning / semantics** | | |
| `HEADER`, `FOOTER`, `NAV`, `MAIN` | ✅ Partial | Recognised + UA CSS / layout as blocks |
| `SECTION`, `ARTICLE`, `ASIDE` | ✅ Partial | Recognised + UA CSS / layout as blocks |
| `FIGURE`, `FIGCAPTION` | ✅ Partial | Recognised; caption association improving |
| `MARK`, `TIME`, `DATA`, `WBR` | ✅ Partial | Parsed; presentation varies by stylesheet |
| `PICTURE`, `SOURCE`, `TRACK` | ✅ Partial | Tags recognised; media pipeline still evolving |
| `DETAILS`, `SUMMARY` | ✅ Partial | Parsed as blocks; widget behaviour incomplete |
| `CANVAS`, `VIDEO`, `AUDIO`, `TEMPLATE` | ⚠️ Limited | Recognised so they do not fall through as unknown; but currently do nothing |
| **Text Formatting** | | |
| Headings (`H1`-`H6`) | ✅ Full | Six levels of headings |
| `P`, `BR`, `HR` | ✅ Full | Paragraphs, line breaks, horizontal rules |
| `PRE`, `LISTING`, `XMP` | ✅ Full | Preformatted / rawtext forms |
| `CENTER`, `DIV`, `SPAN` | ✅ Full | Division and inline grouping |
| `NOBR`, `WBR` | ✅ Partial | Tolerant / HTML5 void `WBR` |
| **Text Style** | | |
| `B`, `I`, `U`, `S` / `STRIKE` | ✅ Full | Bold, italic, underline, strikethrough |
| `TT`, `CODE`, `SAMP`, `KBD`, `VAR` | ✅ Full | Monospace and code styling |
| `EM`, `STRONG`, `CITE`, `DFN`, `ABBR` | ✅ Full | Emphasis and citation |
| `BIG`, `SMALL`, `SUB`, `SUP` | ✅ Full | Size and positioning |
| `FONT`, `BASEFONT` | ✅ Full | Legacy font attributes (still common on Amiga sites) |
| `BLINK` | ✅ Partial | Tolerant mode / no continuous blink paint on _Go_ |
| **Lists** | | |
| `UL`, `OL`, `LI` | ✅ Full | Unordered and ordered lists |
| `DL`, `DT`, `DD` | ✅ Full | Definition lists |
| `DIR`, `MENU` | ✅ Full | Directory and menu lists (UA CSS like `UL`) |
| **Links and Images** | | |
| `A` (anchor) | ✅ Full | Hyperlinks and anchors |
| `IMG` | ✅ Full | Images; _Go_ prefers layout-box sizing for CSS-sized assets |
| `MAP`, `AREA` | ✅ Full | Client-side image maps |
| **Tables** | | |
| `TABLE`, `CAPTION` | ✅ Full | Table structure |
| `TR`, `TD`, `TH` | ✅ Full | Table rows and cells |
| `THEAD`, `TFOOT`, `TBODY` | ✅ Full | Table sections |
| `COLGROUP`, `COL` | ✅ Full | Column grouping / CSS column widths |
| **Forms** | | |
| `FORM` | ✅ Full | Form container |
| `INPUT` | ✅ Full | Classic input types; HTML5 type tokens recognised where wired |
| `SELECT`, `OPTION`, `OPTGROUP` | ✅ Full | Dropdown and list boxes |
| `TEXTAREA`, `BUTTON`, `LABEL` | ✅ Full | Multi-line text, buttons, labels |
| `FIELDSET`, `LEGEND` | ✅ Full | Grouping |
| **Frames** | | |
| `FRAMESET`, `FRAME` | ✅ Full | Classic path (Go paints `NOFRAMES` until frameset host exists) |
| `NOFRAMES`, `IFRAME` | ✅ Partial / Full | `IFRAME` supported; nested history/cancel hardened |
| **Embedded Content** | | |
| `OBJECT`, `PARAM`, `EMBED` | ✅ Partial | Plugins / tolerant embeds |
| `SVG` | ✅ Partial | Via AWebSVG plugin; layout-box scaling for emoji/CSS sizes |
| `SCRIPT`, `NOSCRIPT` | ✅ Full | QuickJS (Go) or AWebJS (classic); `NOSCRIPT` parses as HTML |
| `STYLE` | ✅ Full | Inline CSS on Go; classic APL subset still available |
| `ICON` | ✅ Full | AWeb-specific icon support |

### HTML Features

| Feature | Support | Notes |
|---------|---------|-------|
| Character Entities | ✅ Full | HTML entities (`&nbsp;`, `&amp;`, etc.) |
| Numeric Entities | ✅ Full | `&#nnn;` and `&#xhhh;` formats |
| UTF-8 documents | ✅ Full | TTEngine UTF-8 glyphs; Bullet/diskfont via shared Amiga Latin fold |
| XML Entities | ✅ Partial | Many XML character entities mapped appropriately |
| Tables | ✅ Full | Backgrounds, borders, colspan/rowspan; _Go_ percentage columns capped sensibly |
| Forms | ✅ Full | GET/POST, shared visited/history URLs on _Go_ (`postnr` 0) |
| Frames | ✅ Full | Classic framesets; iframe attach/history fixes on AWebGo |
| Client-side Image Maps | ✅ Full | Including maps defined in other documents |
| Background Images | ✅ Full | `BODY` / CSS backgrounds (capped so icon sheets cannot starve content images) |
| Font Colors/Faces/Sizes | ✅ Full | HTML attributes + CSS `font-family` / size keywords / px / pt / em / % |
| Meta Refresh / clientpull | ✅ Full | Including native Anubis pass-challenge clientpull |
| `data:` / `cid:` URLs | ✅ Full | RFC 2397 / RFC 2111 |
| HTML5 parsing rules | ✅ Partial | Known-element table, rawtext/rcdata, semantic tags; full HTML5 parser compliance still in progress |

### HTML Modes

AWebGo still offers three HTML parsing modes for the wide variety of markup on the Amiga web and beyond:

1. **Strict Mode**: Only recognizes official HTML standards
2. **Tolerant Mode**: Recognizes browser-specific extensions and recovers from common HTML errors (Default)
3. **Compatible Mode**: Attempts to handle severely malformed HTML by relaxing parsing rules

## CSS Support

The **Go engine** is the primary stylesheet pipeline for HTML documents in AWebGo. 

_Go_ engine CSS highlights:

| Area | Support | Notes |
|------|---------|-------|
| Cascade / specificity | ✅ Partial | Document-order `<link>` application; subject-key rule index |
| `@media` | ✅ Partial | Viewport queries (e.g. `max-width`); nested lists AND with parents |
| `@supports` | ✅ Partial | Feature queries for progressive enhancement |
| Selectors | ✅ Partial | Type/class/id/attr; `::before` / `::after` + `content` |
| Box model | ✅ Partial | margin/padding/border, `box-sizing`, overflow |
| Flexbox | ✅ Partial | Flex factors and alignment subset |
| CSS Grid | ✅ Partial | Template tracks / justify-items / justify-self subset |
| Positioning | ✅ Partial | static/relative/absolute/fixed subset |
| Typography | ✅ Partial | `font-family`, weight/style, sizes, UTF-8 runs |
| Colours / backgrounds | ✅ Partial | Named/hex colours; shared `ObtainBestPen` cache; background images |
| Transforms | ✅ Partial | Selected 2D transform support |
| Values | ✅ Partial | `calc()`, `min()`, `max()`, `clamp()` |
| Tables / floats | ✅ Partial | Float shrink-to-fit; percentage columns; Acid1-oriented fixes |

First paint can wait for known stylesheets (or a timeout) so large SSL sheets do not FOUC-then-blank on OS3. Stylesheet and image fetches use netqueue priority so late CSS is not starved by images.

## JavaScript Support

AWebGo offers two engines via **Browser → JavaScript engine**:

| Pref | Engine | Typical use |
|------|--------|-------------|
| Off | — | No script execution |
| AWebJS | Classic `awebjs.aweblib` (JS 1.5 / ECMA-262-3) | Legacy pages / classic document path |
| QuickJS (default) | QuickJS via _Go_ / `quickjs.library` | HTML5 pages, DOM APIs, Acid3-oriented tests |

### QuickJS + _Go_ DOM (default on 5.0alpha1)

On _Go_ documents, QuickJS is wired to a real DOM binding surface rather than empty feature-detect stubs. Supported areas include (among others):

- Core ECMAScript language features from QuickJS
- DOM node construction and tree mutation (`createElement`, `createElementNS`, `appendChild`, …)
- `getElementById` and related document lookups
- Events (`addEventListener`, `dispatchEvent`) with nested dispatch depth suitable for Acid3-style harnesses
- DOM Level 2 **Traversal** (NodeIterator / TreeWalker) and **Range**
- `window` / `document` BOM helpers, timers (`setTimeout` with a 68k-friendly minimum interval)
- Durable **localStorage** (file-backed) where implemented; incomplete storage/canvas/observer APIs are left absent or honestly partial rather than fake-complete
- Optional `window.WebAssembly` façade when `awebwasm.aweblib` is installed (methods no-op if the library is missing)

Shared UI dialogs (`alert` / `confirm`) use the same Syncrequest path as classic AWebJS.

### Classic AWebJS (selectable)

The classic engine still implements **JavaScript 1.5 (ECMA 262-3)** language features, BOM collections, RegExp, `try`/`catch`/`finally`, XMLHttpRequest, and the built-in AWebJS / debugger tools described historically for AWeb 3.6.

### Browser Object Model (BOM) — overview

| Object | Support | Notes |
|--------|---------|-------|
| **window** | ✅ Partial / Full | Navigation, dialogs, timers; _Go_ path extends DOM event model |
| `window.alert()`, `confirm()`, `prompt()` | ✅ Full | Syncrequest UI (AWebGo titles) |
| `window.setTimeout()`, `clearTimeout()` | ✅ Full | _Go_ clamps very short timers for 68k responsiveness |
| `window.location` / `history` / `navigator` | ✅ Full | `userAgent` aligned with HTTP User-Agent |
| **document** | ✅ Partial | Classic collections on AWebJS; _Go_ adds DOM Level 1/2 mutation APIs |
| Forms / links / images collections | ✅ Full | Classic path; _Go_ form submit shares history URLs |
| `document.cookie` | ✅ Full | Cookie jar with RFC 6265 path fixes |

### JavaScript Tools

- **AWebJS**: Standalone JavaScript interpreter for testing scripts outside the browser
- **JavaScript Debugger**: Built-in step-through debugger (classic); QuickJS debug helpers for Go
- **AWebLogDump**: CLI companion that reads the published `AWeb.Diag` snapshot if the browser wedges

## Networking, fonts, and media

| Area | AWebGo 5.0 |
|------|------------------|
| HTTP/HTTPS | amihttp.library; redirects retarget document base; keep-alive / TLS via AmiSSL 5.27+ |
| Cache | AWEB4 disk cache (stage + rename publish) |
| Fetch priority | HTML > CSS/font > JavaScript > other > images, with image slot reserve |
| Challenges | Native Anubis SHA-256 PoW clientpull (not Cloudflare) |
| Fonts | TTEngine UTF-8; bullet.library GlyphEngine fallback; shared UTF-8→Amiga Latin |
| Images | DataTypes / plugins; mediatypes.library picture MIMEs; SVG scaled to layout box |
| Wasm | Optional interpreter + JS façade (`instantiateUrl` for binary-safe loads) |

## Roadmap

### Lineage

The first AWeb APL open source release was version 3.4 (2003). AWeb 3.5 betas existed for several Amiga variants; amigazen project’s **AWeb 3.6** rebuilt from 3.4 with 3.5 improvements cherry-picked, HTML 4 / CSS2 / JS 1.5 completion work, and modern TLS/HTTP.

**AWebGo 5.0** is the HTML5 generation of that project: _Go_ engine + QuickJS + always-on AWEB4 host features.

### AWebGo 5.0

Goals for the 5.0 line:

- Ship a usable HTML5-oriented Amiga browser for real Amiga and Amiga-adjacent sites
- Grow CSS2.1 / selected CSS3 layout (flex, grid, media queries) without locking 68k hardware
- Grow QuickJS DOM / events / storage toward practical modern pages and test suites (Acid2/Acid3 progress, html5test-oriented work) **without** advertising unfinished APIs as complete
- Keep classic AWebJS and classic layout as selectable/fallback paths
- Continue memory, fetch, SSL, and UI stability work on AmigaOS 3.2 and 4.1

### What’s new heading into 5.0alpha1 (summary)

- _Go_ HTML source/copy drivers preferred for `text/html`
- QuickJS default; AWebJS still available
- HTML5 tag table, `@media`/`@supports`, flex/grid/calc subset, UTF-8 text pipeline
- amihttp-only aweb link, Anubis solver, fetch priority, mediatypes images, optional Wasm façade
- AWebGo branding, modern toolbar (padlock + activity), diag log dump tooling

See [CHANGELOG.md](CHANGELOG.md) for the detailed 3.6-era history that this release builds on.

### Earlier AWeb 3.6 milestones

AWeb 3.6 beta/alpha releases delivered HTTP/1.1 keep-alive, gzip/chunked, AmiSSL 5.27, TTEngine UTF-8, experimental APL CSS/XHTML, Gemini/Spartan, AWebView, XMLHttpRequest, commodity support, and full relevant 3.5 integration. Those foundations remain part of AWebGo.

## Frequently Asked Questions

### What is the ultimate aim of AWebGo?

Finish the job AWeb started: a deeply Amiga-integrated browser (ReAction, DataTypes, ARexx, BOOPSI plugins) that keeps up with the web standards Amiga users actually need. In 2026 that means an honest HTML5 / modern CSS / capable JS subset on classic hardware — not a Chromium port, and not fake APIs that only exist to score on feature tests.


### Why the name _AWebGo_?

The _Go_ sound can variously mean _5_ or _language_ in Japanese. AWebGo is AWeb version 5, supporting HTML5 class languages, including CSS3 and JavaScript 6. _Ikimimasho!_

### Is AWebGo replacing AWeb 3.6?

No, both versions will remaining supported by amigazen project for the foreseeable future.

AWeb 3.6 will not add any major new features, with improvements from AWebGo backported where both versions share the same code. AWeb 3.6 will remain the final form of the original AWeb 3 line, with the original HTML engine. AWebGo will continue the AWeb legacy striving to support the modern web to the full extent possible on Amiga platforms.

### Why is there no AWeb 4?

It's unlucky.

### Will AWebGo support modern websites?

Many sites still work with an HTML5 subset, sensible CSS, and DOM/JS. AWebGo targets that sweet spot for AmigaOS. Full CSS3/WebGL/Service Worker/Electron-class apps are out of scope for 68k; where a feature is incomplete it should be absent or clearly partial — see engine stub-debt policy in the wider AWeb tree.

### Does AWebGo work on Workbench 3.1, 3.5 or 3.9?

AWebGo is built and tested primarily with NDK 3.2. It may still run on 3.1+ClassAct or 3.5/3.9 ReAction with progressive feature checks. Networking expects a bsdsocket.library (Roadshow / UAE networking heavily tested). AmiSSL 5.27+ is required for TLS.

### Will this be available for OS4, AROS or MorphOS?

AWebGo runs on OS4 as a 68k binary with OS4-specific fixes carried forward from 3.6. Native re-merges for OS4/AROS/MorphOS remain desirable once the classic build is stable.


### Can I contribute to the new AWebGo?

Yes please! Whether code, testing or translations and documentation, all contributions are welcome and will remain free and open source in the spirit and letter of the AWeb Public License. See also (CONTRIBUTING.md)

## Contact

- At GitHub https://github.com/amigazen/aweb3/
- on the web at http://www.amigazen.com/aweb/ (Amiga browser compatible)
- or email aweb@amigazen.com

## Acknowledgements

*Amiga* is a trademark of **Amiga Corporation**.

Original AWeb by Yvon Rozijn, released as AWeb APL to the open source community.

AWeb 3.6 and AWebGo changes Copyright (c) 2025–2026 amigazen project.

_Go_ engine Copyright (c) 2026 amigazen project.
MediaTypes Copyright (c) 2026 amigazen project.
AmiHTTP Copyright (c) 2026 amigazen project.
AmiTLS Copyright (c) 2026 amigazen project.

