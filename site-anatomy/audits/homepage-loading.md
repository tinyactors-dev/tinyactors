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
settings. There was no scrolling or input. The original Chrome recording captured
about 1.26 MB in the page target by the time the chart appeared. Worker
network events were outside that recording. A browser without JavaScript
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
2. **The headline can arrive long before the exhibit.** On throttled mobile,
   the chart appeared around 21 seconds. The original Chrome resource
   timing covered the page-level WebAssembly fetch for presence. A
   follow-up Lighthouse trace also saw both anthill Workers fetch the
   same URL. The page-level transfer end does not measure when the
   Workers finished loading or compiling their copies.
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


## Cache and Lighthouse follow-up

The [WebAssembly response](https://tinyactors.dev/vendor/tinyactors-wasm/tinyactors.wasm)
sent `Cache-Control: public, max-age=0, must-revalidate`, an ETag, and
`CF-Cache-Status: HIT`. An explicit request with the returned ETag got
`304 Not Modified`. The browser may store the bytes but must revalidate a
stale response before reusing them. An edge hit does not establish a
browser cache hit.

Lighthouse 12.8.2, one cold navigation per preset, used its default
simulated throttling. The results are lab measurements.

| Metric | Mobile | Desktop |
| --- | ---: | ---: |
| Performance score | 70 | 97 |
| First Contentful Paint | 1.29 s | 0.37 s |
| Largest Contentful Paint | 1.29 s | 0.39 s |
| Speed Index | 5.92 s | 1.73 s |
| Total Blocking Time | 1,241 ms | 14 ms |
| Cumulative Layout Shift | 0.033 | 0.002 |

Both Lighthouse runs observed three full responses at roughly 479 kB each
for the same file. The mobile initiator trace shows one request from
presence on the page and two from anthill Workers. This explains why
Lighthouse counted 2.4 MB while the original page-target capture measured
1.26 MB. They observed different sets of requests.

Two cold and repeat-visit pairs used the mobile profile with browser cache
enabled. On the repeat visits the Follow another ant control appeared at
18.4 and 19.0 seconds. Both repeat visits still received a full 200
response for the page-level WebAssembly fetch. The explicit 304 check and
the browser capture therefore describe different requests.

The earlier 21-second result measured startup. Once the chart was
visible, four separate four-second animation-frame samples ranged from
about 12 to 30 FPS under 4× CPU slowdown in Chromium's 2D renderer.
The 95th-percentile frame interval ranged from 67 to 117 ms. Those
measurements show that rendering can also be choppy on this setup.
They measure frame delivery for the page and do not isolate actor
throughput or predict physical phone performance.

## On-demand homepage rollout

The `e4584c36` deployment keeps a captured anthill frame in the hero.
Readers can start the real simulation there. The lower exhibits load as
their positions approach the viewport. The ant menu still opens
immediately. Its presence client connects when the menu opens.
The homepage also uses a smaller Newsreader font with the weight axis
preserved, and IBM Plex Sans now serves one variable file across weights.
The Newsreader asset is an optical-size 32 instance of the design system
font, subset to the Latin glyphs used on the landing page.

Lighthouse 12.8.2 ran twice per default preset against the public homepage
with cold browser state and simulated throttling. These runs measure
initial navigation. They transferred no WebAssembly bytes. The browser
interaction check separately started the real anthill, followed a second
ant, and reached all four lower exhibits. The ant start link also worked
as a link to the full demo with JavaScript disabled.

| Run | Performance | First Contentful Paint | Largest Contentful Paint | Speed Index | Total Blocking Time | Layout shift | Transfer |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Mobile 1 | 100 | 1.15 s | 1.45 s | 1.27 s | 0 ms | 0.000 | 203 KiB |
| Desktop 1 | 100 | 0.36 s | 0.48 s | 0.39 s | 0 ms | 0.000 | 221 KiB |
| Mobile 2 | 100 | 1.15 s | 1.60 s | 1.15 s | 0 ms | 0.000 | 203 KiB |
| Desktop 2 | 100 | 0.36 s | 0.44 s | 0.37 s | 0 ms | 0.000 | 220 KiB |

## Automatic anthill startup

The `a0207a69` deployment uses a high-density capture for the preview
and replaces it when the first live actor report and chart are ready.
The preview stays in place if loading fails. After the initial page
paints, the homepage fetches and compiles one WebAssembly module and
shares it with both colonies. Each colony Worker also prepares its own
terrain bitmap.

A cold Lighthouse 12.8.2 run on the public homepage scored 96 on mobile
and 100 on desktop. Largest Contentful Paint was 1.43 seconds on mobile
and 0.52 seconds on desktop. Total Blocking Time was 203 ms and 10 ms,
respectively. The earlier 100 scores on both presets applied to the
click-to-start version.
