# Homepage loading audit

Measured on 3 December 2026 at https://tinyactors.dev/. The baseline was
`649e8e31` and the promoted homepage was `d79448aa`. The promoted page
renders the actor-layer animation and the updated reconnect result. The
old preview URL redirects to the homepage.

## Cold loads

Times are medians. A row with one run reports that observation.

| Profile | Runs | First paint | LCP | Other exhibits ready | Live ant chart | Layout shift |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Desktop, 1440 × 1000, unthrottled, baseline | 2 | 0.52 s | 1.15 s | 1.28 s | 3.38 s | 0.026 |
| Mobile, 390 × 844, 1.6 Mbps down, 750 kbps up, 150 ms latency, 4× CPU slowdown, baseline | 2 | 1.25 s | 1.25 s | 4.15 s | 19.77 s | 0.044 |
| Slow mobile, 390 × 844, 400 kbps down and up, 300 ms latency, 6× CPU slowdown, baseline | 1 | 3.58 s | 3.68 s | 13.07 s | No control by 49 s | 0.022 |
| Desktop, 1440 × 1000, unthrottled, promoted | 3 | 0.40 s | 0.40 s | 1.24 s | 3.39 s | 0.001 |
| Mobile, 390 × 844, 1.6 Mbps down, 750 kbps up, 150 ms latency, 4× CPU slowdown, promoted | 3 | 1.16 s | 1.16 s | 4.26 s | 21.32 s | 0.032 |
| Slow mobile, 390 × 844, 400 kbps down and up, 300 ms latency, 6× CPU slowdown, promoted | 2 | 3.65 s | 3.70 s | 13.07 s | No control by 49 s | 0.022 |

### Individual promoted runs

- Desktop 1 — first paint 0.40 s, all four other exhibits 1.35 s, live ant chart 3.67 s.
- Desktop 2 — first paint 0.43 s, all four other exhibits 1.24 s, live ant chart 3.39 s.
- Desktop 3 — first paint 0.32 s, all four other exhibits 1.02 s, live ant chart 3.31 s.
- Mobile 1 — first paint 1.27 s, all four other exhibits 4.26 s, live ant chart 21.32 s.
- Mobile 2 — first paint 1.15 s, all four other exhibits 4.33 s, live ant chart 20.46 s.
- Mobile 3 — first paint 1.16 s, all four other exhibits 4.15 s, live ant chart 21.63 s.
- Slow 1 — first paint 3.75 s, all four other exhibits 13.58 s, live ant chart pending at 49.53 s.
- Slow 2 — first paint 3.56 s, all four other exhibits 12.55 s, live ant chart pending at 49.33 s.

First paint is Chromium's first contentful paint. The largest-contentful-paint
(LCP) element on the promoted page was the hero heading or intro paragraph. The live chart marker is
when the Follow another ant control arrived. The other exhibits were
ready when all four playback controls were available. Layout shift is the
largest session window of shifts that occurred without recent input.

These are synthetic lab tests from one cloud machine, with fresh browser
contexts and browser cache disabled. Network values are Chromium DevTools
settings. There was no scrolling or input. Full mobile loads transferred
about 1.26 MB by the time the chart appeared. A browser without JavaScript
still showed the deployment explanation. This audit does not measure
field percentiles or responsiveness during real visitor sessions.

## Findings

1. **The obsolete artwork came from two different paths.** The hero CSS
   drew a large ant mark until the live hero attached. The deployment
   section embedded an SVG before the animation arrived. Both kept
   showing longer with throttling, and neither appeared in promoted
   cold-load runs. The baseline mobile checks still found the old hero art at
   about 4.4 seconds and the old deployment SVG at about 3.5 seconds. The deployment explanation is now ordinary page
   content, so it remains readable while the animation is unavailable.
   [Homepage content](../../website/content/pages/home.xml) · [Homepage styles](../../website/demos/homepage-motion/layout.css)
2. **The headline can arrive long before the exhibit.** On throttled
   mobile, the late hero work includes the Worker runtime, about 479 kB
   just for the completed WebAssembly download. On mobile that download
   ended well after the headline and before the follow control appeared.
   On the slow profile, the WebAssembly response had started, but its transfer
   had yet to finish at the observation cutoff. LCP understates the wait for
   the demo.
3. **Below-the-fold exhibits compete for startup bandwidth.** The
   homepage entry module statically imports the exhibit modules and
   starts all their data requests. In the mobile tests the four other
   controls were present without any scroll. The chart viewer alone
   accounted for about 144 kB of completed transfers.
   [Homepage entry module](../../website/demos/homepage-motion/main.mjs)
4. **Fonts account for about 317 kB of a full cold load.** The IBM Plex
   Sans requests at weights 400, 500, and 600 each transferred about
   46 kB. The three files have the same digest and expose a variable
   weight axis. Serving them through one ranged font declaration could
   remove two transfers without changing the family.
   [Font declarations](../../.agents/skills/tinyactors-design/tokens/fonts.css)
5. **The desktop layout stabilizes earlier.** The desktop layout shift
   metric fell from about 0.026 to 0.001 when the hero kept its final
   column widths from first render. On mobile, inserting the plate and
   bringing the followed ant into view still moved nearby content.

## Follow-up order

1. Start the hero independently and load the lower exhibits as the reader
   approaches them. Measure time to the live hero as a separate outcome.
2. Keep the hero's plate the same size while the Worker boots. Give
   readers a stable first frame or a visible loading state for the real
   chart, with a working text path when the Worker cannot start.
3. Deduplicate the variable Sans requests and retest cold mobile. Check
   the actual hero type and wrapping when changing the font declarations.
