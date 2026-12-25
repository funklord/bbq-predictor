# bbq-predictor

Read `~/.claude/CLAUDE.md` for prime directives.

This document is authoritative. Where it and the code disagree, the
document wins -- but the disagreement is raised rather than silently
resolved in either direction.

## 0. What this is

A C++/Qt Widgets weather applet, living in the system tray and in a
window.

**The single most important feature is the high-resolution
temperature and rain graphs from Weather Underground. Everything else is
secondary.** That sentence is the whole brief, and it is load-bearing:
where a decision trades graph quality against anything else, the graph
wins.

- App id: `se.vibes.bbq-predictor`
- Symbol prefix: `bbq_`
- Version: one place, the `VERSION` file
- Where things stand: the newest status section, sec 16.134
  (2026-11-25)

### 0.1 The name

**The name describes the program now**, which it did not for most of
this project's life. It was `bbqpredictor` and the grilling prediction
was deferred; the prediction is sec 7 and the spelling is kebab-case,
which `code-style.md` already allows as the package-system spelling and
which a Debian package would have to use anyway.

The rename is worth one note beyond the spelling, because it cost
something not obvious. **`QStandardPaths::AppConfigLocation` is derived
from the application name**, so renaming the program moved the
configuration out from under it -- and the file it left behind was the
one holding the pinned station, which is the single setting the applet
cannot work without. Copied across by hand rather than lost. Anything
that renames this program again has to move that file with it.

The symbol prefix stayed `bbq_` throughout, and the include guards
`BBQ_`. Both were already short enough not to carry the project's full
name, which is why neither had to move.

## 1. Toolkit

**Qt Widgets. Not QML, not QtQuick.** This is the global harmonization
rule, and it is also the right answer for a dense custom-painted graph.
Nothing in this tree requests `QT += quick`; that is deliberate, and this
line is the tripwire for the next person tempted to add it "for just one
screen".

Built against Qt 6.8 with qmake, wrapped by a hand-written top-level
Makefile -- the same split beerssh uses, and for the same reason: moc,
uic and rcc do not fit hand-written pattern rules, but everything else in
the tree is a plain Makefile and should look like one.

## 2. The data sources

Plural, deliberately. Weather Underground comes first and is the reason
the project exists, but it is **the first provider rather than the only
one** -- see sec 2.7.

### 2.1 The problem

**Weather Underground has had no public API since the end of 2018.** This
matters more here than it usually would, because the WU graphs *are* the
product. The most important feature rests on the least certain
foundation, and pretending otherwise would be the wrong kind of quiet.

### 2.2 The decision

**The API key is scraped from wunderground.com's own page bundle.**

Chosen deliberately, with the alternatives on the table: a personal
weather station would earn a legitimate `api.weather.com` key, and
MET Norway or Open-Meteo would supply comparable resolution for free
without a key at all. Scraping was picked anyway. It is recorded here so
that it reads as a choice rather than as something nobody thought about.

**It violates Weather Underground's terms of service, and it will break.**
Not "may" -- the key rotates, the bundle gets reorganised, and the
extraction pattern is the first thing to go. Three consequences follow,
and each is a requirement rather than a nicety.

### 2.3 The key is runtime state, never a build constant

Extraction happens at startup, into a cache, with a re-extract path
triggered by the first 401. A key baked in at compile time turns the
application into a brick on whatever Tuesday WU rotates it, and the only
fix is a rebuild the user cannot perform.

### 2.3.1 The queued-request connections were not paired

**Found by reading, not by running. Fixed, and the fix is tested.**
Kept here in full because the reasoning is the useful part: this is the
only defect in the project that no amount of running would have
surfaced.

When `bbq_wu_client::send` is called before a key exists, it makes
*two* connections to the key source -- one to `acquired` that resends
the request, one to `failed` that reports it -- and each lambda tears
down only its own. So whichever fires, **the other survives**.

That is not merely a leak:

- **Acquisition succeeds.** The `failed` connection stays live. A later
  failure -- after a 401 invalidates the key (sec 2.3) -- fires it and
  emits `failed` for a product that already completed. The feed calls
  `finish_one()` again for a request it already counted.
- **Acquisition fails.** The `acquired` connection stays live. The next
  successful acquisition re-fires it and re-sends a request that
  already reported failure, producing a second answer for one request.

Either way the outstanding count is decremented more often than it was
incremented. `finish_one()` clamps at zero, so nothing goes negative --
it emits `settled` **early**, while requests are still in flight. In
`--fetch-once` that ends the loop before the data lands; in the applet
it is a spurious settle.

**The fan-out makes it worse.** A cold start with a station queues four
Weather Underground requests behind one key acquisition, so there are
four pairs, and every 401 retry cycle adds more.

The fix is not a third teardown but a different shape: the pending
requests are held in a list, the key source is connected **once** in the
constructor, and whichever signal arrives drains that list. There is no
per-request bookkeeping left to get wrong.

`waiting()` exists so the queue's emptiness is assertable from outside,
which is what makes the test below possible at all.

Why it never bit in practice: every observed run acquired a key on the
first attempt and never got a 401, which is the one path that leaves
the stale connection reachable. **It worked because the failure case
had not happened yet**, which is exactly the kind of correctness this
project does not want to rely on.

**How the fix is known to work.** `test/test_client.cpp` drives the key
source's outcomes by hand -- queue two requests, report a failure,
then report an acquisition -- and asserts the queue stays empty. The
old mechanism was reinstated deliberately and the test fails against
it, at the assertion after the acquisition, with one request re-queued
that had already been answered. It passes against the fix. A test that
was not watched failing is not yet evidence of anything.

The test found something on the way, which is recorded because it is a
better example than the defect it was written for. Its first version
used `QTEST_APPLESS_MAIN`, and **without a `QCoreApplication`,
`QNetworkAccessManager` returns null replies** -- so the code under test
was connecting to `nullptr` and every assertion held for reasons
unrelated to the queue. It passed. The only sign was a warning in the
log. It runs `QTEST_GUILESS_MAIN` now, against a dead proxy on
localhost and without ever spinning the event loop, so nothing leaves
the machine and every assertion is synchronous.

### 2.3.2 A stalled connection used to be fatal, permanently

**No request had a deadline.** Found by reading, confirmed by measuring
against a server that accepts connections and never answers.

A reply that never finishes never calls `finish_one`, so `m_outstanding`
never returns to zero -- and `tick()` refuses to start a round while
anything is outstanding, deliberately, so that a slow round is never
stacked on top of itself. Together those two correct behaviours make one
stalled socket **permanent**: the graph freezes, auto-refresh stops for
the life of the process, the tray goes red at two hours and stays red,
and nothing short of a restart recovers. If the stall is the key page
rather than a band, `m_in_flight` never clears either, so every request
queued behind it waits for ever too.

Measured both ways, forty-five seconds against the stalling server:
before, six requests and not a single completion. After
`setTransferTimeout(30 s)`, every request fails at the deadline,
`m_outstanding` unwinds to zero, `settled` fires, and the next heartbeat
retries.

Thirty seconds is chosen for a slow mobile link, which sec 11 makes a
real case rather than a hypothetical one. A timeout arrives as an
ordinary reply error, so every band's existing failure path already
handles it -- no new branch, which is why the change is one line on the
manager the four providers share.

### 2.3.3 One null timestamp claimed the band began in 1970

The forecast readers take time from `validTimeUtc` where it exists and
from `validTimeLocal` otherwise. The local path discards the whole band
on a single unparseable timestamp, and says why: a series missing an
arbitrary sample from its middle draws a gap that means nothing.

**The UTC path had no such guard**, and `QJsonValue::toDouble()` answers
0 for anything that is not a number. So one null became a sample at the
epoch -- and that is not a small wrong number. The series then claims to
begin on 1 January 1970: `begin_utc()` says so, the composite's coverage
says so, and the graph draws a gap of fifty-odd years beside an hour of
weather.

Both paths are equally strict now. **A guard on one branch of a choice
and not the other is decoration**: the input decides which branch runs,
and the input is the thing being defended against.

Found by reading rather than by a failure, and pinned by a test that was
watched failing first -- a null in the middle of an otherwise ordinary
hourly response.

### 2.4 Staleness is visible, always

This is the fragile joint in the whole program, and its failure mode is
not an error -- it is **a graph that keeps drawing yesterday's curve
while looking perfectly healthy.** A stale graph that looks fresh is
worse than no graph, because a decision gets made on it.

So: the last successful fetch time is part of the display, not hidden in
a tooltip, and a failed refresh is visible in the tray icon as well as in
the window. A silent fall back to cached data is a defect.

### 2.4.1 Two bands were never refreshed at all

The heartbeat only ever asked Weather Underground. The radar and
extended bands were fetched once, in the startup burst, and never
again -- `tick()` walks the `bbq_wu_product` values, and neither of
those bands is one.

**Sec 2.4's staleness rule then reported it correctly, and looked like a
bug of its own.** `oldest_fetch_utc()` takes the oldest fetch across
every band precisely so a stalled one cannot hide behind fresh ones, so
the tray turned red exactly two hours after every launch and stayed red
while the four WU bands refreshed perfectly. The detector was right. The
refresh was incomplete.

The same reading found a second fault in the same place: the startup
fetches called the client directly instead of going through `attempt()`,
so nothing recorded that the bands had been asked for. The first
heartbeat saw a last-attempt of zero for all of them and refetched every
band **sixty seconds after launch**, which is exactly what the freshness
table exists to prevent, against the one provider whose quota is not
ours to spend.

Both measured, before and after, by tracing every outbound fetch across
two heartbeats. Before: six bands at startup, then four again at +61 s,
and radar and extended never again. After, with the two intervals
shortened so a heartbeat had to pick them up: six at startup, then only
radar and extended at +61 s and +121 s, and the WU bands silent until
their own intervals came due.

Every fetch goes through an attempt now, and an attempt is what records
the time -- the two are one operation rather than two that have to be
remembered together.

### 2.5 Be a polite client

A scraped key is somebody else's quota, and hammering is what gets a key
pattern noticed and closed. Cache to disk, survive a restart without
refetching, and poll no faster than the data behind the endpoint actually
updates -- which for an hourly forecast is not every thirty seconds. This
is self-interest as much as manners.

### 2.5.1 The refresh intervals

Auto-refresh is per band, not one interval for everything, because the
bands do not change at the same speed. Refetching all of them on the
fastest schedule would be several times the requests for no extra
information -- against somebody else's quota, on a scraped key.

| Band | Interval | Why |
|---|---|---|
| Current | 5 min | the station's own reporting cadence |
| Observed | 10 min | it lags by up to twenty minutes anyway (sec 3.9.1), so a tighter interval mostly re-downloads the same rows |
| Nowcast | 15 min | its own step |
| Hourly | 60 min | a fifteen-day forecast does not move between breakfast and lunch |

Two details make this polite rather than merely scheduled.

**The clock is checked, not counted.** A one-minute heartbeat decides
nothing on its own; each band's interval is measured against the wall
clock, so the tick rate bounds only how *late* a refresh can be, never
how often one happens.

**Backoff is on attempts, not successes.** A band whose endpoint is
failing never advances its success time, so it would look permanently
due and be retried every minute. The schedule therefore records when
each band was last *tried*. Staleness on the display still reads the
success times (sec 2.4), so a band failing quietly still shows as old
-- the two clocks answer different questions and are kept apart.

**Rounds never overlap.** A slow round is not given a second one on top
of it; the tick skips, which costs at most a minute.

### 2.6 The endpoints, as observed

**Observed on 2026-08-07 against the live service, not read off a
document.** Every row below was fetched and its response inspected; the
cadences, field names and orderings are what came back, not what an API
reference claims. This is unofficial and undocumented, so it will drift
-- re-observe rather than trusting this table's age.

| Band | Endpoint | Cadence | Span |
|---|---|---|---|
| Observed, fine | `/v2/pws/history/all` | **5 min** (288 rows/day) | one day per request |
| Observed, hourly | `/v2/pws/history/hourly` | 60 min (24 rows/day) | one day per request |
| Observed, now | `/v2/pws/observations/current` | latest | -- |
| Nowcast | `/v3/wx/forecast/fifteenminute` | **15 min** (28 points) | 7 hours |
| Hourly | `/v3/wx/forecast/hourly/15day` | 60 min (360 points) | 15 days |
| Daily | `/v3/wx/forecast/daily/{3,5,10}day` | daily | 3-10 days |
| Historical, ICAO | `/v3/wx/conditions/historical/hourly/1day` | 60 min, **descending** | 24 hours |

All take `apiKey`, plus `geocode=lat,lon` (v3 forecast), `stationId` (v2
PWS) or `icaoCode` (v3 historical), with `units=m&language=en-US&format=json`.

### 2.6.1 Extracting the key

A 32-character lowercase hex string. The page carries it in two distinct
forms, and **the difference decides whether extraction works:**

- A **config blob with several named keys** -- `SUN_API_KEY`,
  `WX_API_KEY` and others. These have *different scopes*. The weather
  endpoints above answer to `SUN_API_KEY`; another key from the same blob
  is a plausible-looking 32-hex string that fails on the endpoints
  actually wanted.
- **Fully-formed request URLs** embedded in the server-rendered payload,
  as `https://api.weather.com/v3/...?apiKey=<32 hex>&...`.

**Extract from the request URLs, not the config blob.** A key harvested
from a URL is one the site itself just used successfully against that
endpoint family, which is evidence; a key harvested by name from a
config object is a guess that the name means what it looks like. Match
`apiKey=([0-9a-f]{32})` and prefer a hit whose URL path matches the
endpoint about to be called.

#### 2.6.1.1 The scrape fails about half the time, and nothing retries

Measured 2026-09-03, six consecutive runs of `--fetch-once` against a
working network: three acquired a key and three failed with

    no API key: Error transferring
    https://www.wunderground.com/forecast - server replied:

**It is not this machine and not the user agent.** `curl` fetched the
same page four times in the same minutes -- HTTP 200, 1.6 MB each --
with the app's agent, with a different one, and with none at all. So the
site is up, the network is fine, and the failure is intermittent on
WU's side or in the request Qt builds. The empty reason phrase after
"server replied:" is the whole of what the reply carried.

**What it costs is a whole round.** `acquire()` is asked once per round;
when it fails, `failed` is emitted and no band is fetched, so a failed
scrape means that round yields nothing. Nothing retries within the
round. At a minute's cadence in the foreground that is tolerable, and it
is the difference between fetching and not fetching for a phone that is
opened, looked at once, and closed -- which sec 15.1 records as the
ordinary case.

This is sec 2.2's prediction arriving in a smaller form than expected:
not the pattern breaking, but the page refusing often enough to matter.

**Three attempts, by the copyright holder's instruction**, spaced 900 ms
apart. The pause is not politeness for its own sake: this is somebody
else's quota (sec 2.5), and three requests in the same millisecond is
the shape of thing that gets an address blocked rather than served.

**Only a TRANSFER failure is retried.** A page that arrives and carries
no key is the failure sec 2.2 predicted, and asking for the same page
again returns the same page -- retrying that would turn one clear
diagnosis into three of them.

Tested against a proxy pointing at a closed port on loopback, which
makes every transfer fail at once and without leaving the machine. That
is what lets the retry be exercised at all: the real failure is
intermittent and cannot be asked for. The spy is WAITED on rather than
read immediately, because the attempts are spaced and a test that looked
straight away would see one and call it three. Sabotaged by giving up on
the first refusal.

#### 2.6.1.2 The refusal is a 404 aimed at our client, not at this network

Sec 2.6.1.1 recorded the scrape failing about half the time and called
the empty reason phrase a transfer failure. It is not. The app's own
status line says what it is:

    last error: nearby: no API key: Error transferring
    https://www.wunderground.com/forecast - server replied with
    status code 404

**A 404 is a decision, not a hiccup.** Measured either side of it:

    curl, desktop, app's user agent, 5 runs      200 every time
    curl, desktop, no Accept / Qt encodings      200
    curl, desktop, HTTP/1.1 and HTTP/2 forced    200
    curl ON THE PHONE, same network, same UA     200
    our app on the phone                         404, repeatedly
    our app on the desktop                       succeeds 5 of 6

So it is not the URL, not the user agent, not the headers, not the
phone's network and not its address -- the phone's own `curl` reaches
the page from the same wifi seconds before the app fails on it. What is
left is the client: Qt's request, and on Android the TLS stack this
project SHIPS ITSELF (sec 11.3's bundled OpenSSL) rather than the
platform's. A handshake is fingerprintable and CDNs fingerprint them.

**It is temporal as well as client-specific**, which is what stops this
being a clean conclusion: the phone collected 1721 observations happily
until about 00:09 local and has been refused since, while the desktop --
different TLS, same code -- still mostly succeeds. Rate limiting keyed
on address and client would look the same from here.

**The status line is what diagnosed it**, after logcat had been read
twice without finding it. Sec 2.4 exists so that a band that stops
arriving says so somewhere a person can see; this is that paying for
itself, and it is the reason the message carries the band name and the
server's own words rather than a tidied summary.

**Done, and it worked.** The key page is fetched through Android's
`HttpURLConnection` -- the platform's TLS rather than the OpenSSL this
project bundles -- and the status line went from

    missing: observed current nowcast hourly
    last error: nearby: no API key: ... status code 404

to `Oldest band fetched 03:04:29` with nothing missing and no error. The
pinned station's backfill ran for the first time in the same round: 288
observations for ISUNDB5, which had none, because a pinned fetch needs a
key like everything else.

Three things about the shape of it, since a second HTTP path is a cost
and should stay small:

- **It is one GET, for one URL, used by one caller.** Everything else
  this program fetches still goes through Qt. `PageFetch.java` returns
  the body or null and makes no decisions: the caller cannot act on the
  difference between a refusal and a timeout, and a null keeps the retry
  in one place rather than two.
- **On a worker thread**, because Android throws
  `NetworkOnMainThreadException` for exactly this, and a synchronous
  fetch on the UI thread would freeze the window for as long as the page
  takes. The answer is posted back through the event loop and guarded by
  a `QPointer`: the source can be destroyed mid-flight, and a reply to a
  deleted object is a crash rather than a wasted fetch.
- **The retry and the parsing did not move.** `send()` branches on
  platform and both branches end in `page_arrived()`, so the three
  attempts of sec 2.6.1.1, the distinction between a page that will not
  arrive and one that arrives without a key, and `extract_key` itself
  are shared. Only the transport differs, which is the only thing that
  was wrong.

**The two Android fixes are for two different faults, and that was
checked rather than assumed.** Sec 2.6.5.1 found that WU serves a stale
body to gzip-encoded requests, which raises an obvious doubt about this
entry: if the 404 was also the compressed variant, the JNI path would be
a workaround for a fault that no longer exists. It is not. Measured
three times in a row, the key page answers 200 to identity AND to gzip,
while the app was refused repeatedly -- so the encoding fix does not
supersede this one, and removing it would return the phone to no key at
all.

**A probe of mine was wrong twice on the way**, in the same way both
times. The Java class was reported absent because `classes.dex` was
searched and this is a multidex build -- it is in `classes4.dex`. And
the cause was hunted in logcat twice before the app's own status line
was read, where it had been all along. A probe pointed at the wrong file
says what that file holds, not what was asked.

#### 2.6.1.3 The page now usually carries no key, so the key is kept

Found 2026-10-22 when `bbq-predictor-publish` (sec 15.13), installed on
a bare trixie, could not publish a single round, and confirmed from this
desk the same hour. Two changes on WU's side, and one in this program
that had been cheap until the publisher made it expensive.

**The page varies, and it is not only our client any more.** Ten curl
fetches spaced four seconds apart, the program's user agent, identity
encoding:

    /forecast    404 (82 KB, no weather key) four times; 200 (558 KB,
                 key in weather URLs) once
    /            200 (99 KB shell, no weather key) five times out of five

The 664 KB render of the home page, with the working key in a dozen
weather-endpoint URLs, came back once that evening and not again. So
sec 2.6.1.2's "curl gets 200 every time" is no longer true: curl is
refused too, and when it is not refused it is mostly handed a shell.
Switching the scrape to the home page was tried and reverted -- it
served the shell five times running.

**The shell carries one key, and it is the wrong one.** It sits in an
advertising-configuration URL on weather.com, and every weather endpoint
refuses it (401 on the station and hourly endpoints, measured). The
extractor's last-resort fallback -- any `apiKey=` in any URL -- took it,
so a round reported "Host requires authentication" six times where the
truth was "the page had no key". That is the failure the extractor's own
comment warned of: a fallback that supplies a broken key is worse than
failing. The fallback is gone; a key is taken only from a weather
endpoint's URL.

**A keyless page is retried now**, within the same three attempts. The
code said asking again would return the same page, which today's
sampling disproves: WU alternates. The message for the last attempt says
the page carried no weather key, where it blamed the pattern -- a cause
nothing had tested.

**The expensive part was ours: the key lived in memory alone.** The
window is one process and scrapes once, so that cost nothing. The
publisher is a new process every five minutes, so it scraped every
round, and at one fetch in ten nearly every round fetched nothing. The
key is kept in the store now (`wu_key` among its named values, which the
store's API calls `state_value` since this is not the server's state),
reloaded when the store opens, and cleared when the client throws it
away on a 401 -- so a dead key costs one refused request, not one per
round. `remember()` takes only 32 lowercase hex, so a damaged store
cannot hand the endpoints a string that was never a key.

**Measured.** Three publisher rounds from an empty home: the first was
refused three times (404) and failed; the second scraped a key and
published; the third published with a DNS trace showing `api.weather.com`
and `api.met.no` looked up and `www.wunderground.com` not at all. Keys
are long-lived -- the working one was unchanged through the evening --
so the scrape is now a rare event rather than the first step of every
round. `test_feed` has three feeds on one store standing in for three
rounds, and fails with either the reload or the clearing removed;
`test_client` covers the shell and the full page, the keyless retry and
what `remember()` refuses.

#### 2.6.1.4 Each attempt asks a different page

Asked for by the copyright holder 2026-10-23, after a fresh server
package published nothing because every round failed at the key page
(sec 15.14). The three attempts of sec 2.6.1.1 had asked one page three
times; they now ask `/forecast`, then the hourly page, then the city
weather page, the holder's three-attempt budget unchanged.

**What the pages serve changes by the minute, which decides what this
can buy.** Three spaced curl fetches each of eight pages, then again
twenty minutes later:

    /hourly/se/stockholm     3 of 3 with a key, then 0 of 6 (127 KB shell)
    /forecast                2 of 3, then 3 of 6, the rest 404
    /weather/se/stockholm    1 of 3
    /forecast/se/stockholm   1 of 3
    / , /dashboard/pws/..., /history/..., /maps    0 of 3 each
    /10day, /hourly          404 every time

Encoding was ruled out on the second pass (identity and gzip alike,
since sec 2.6.5 had found a gzip-only stale variant once): the same page
gave the same variant either way. So there is no page that reliably
carries the key, and a ranking is a guess about the next few minutes.
Three pages are three different draws where one page asked three times
was three draws on whatever it was serving at that moment, and that is
the whole of the gain.

**Measured, cold** -- four publisher rounds each with no stored key, 20
s apart: one acquired a key on its second page, three found no key on
any of the three. That is no better than the single page managed from
this desk the evening before, and is the honest result: on a bad
evening a fresh install waits for the timer to come round, and sec
2.6.1.3's stored key is what makes that a one-off. `test_client` reads
the three requests and fails if they repeat a page.

**It broke the Android build, unseen for half a day.** The Android branch
of `send()` gained `const char *const page` for the attempt's URL, and
the result inside the thread is also called `page`, which shadows it in
its own initialiser; nothing the desktop builds compiles that branch,
so every gate passed. Found by building the APK, fixed by naming the URL
`address`. No desktop package was affected.

**Two options this did not take** -- more attempts on a cold start, and
a key built into the binary -- were put to the holder and are moot:
sec 2.6.1.5 found that every page carries a working key after all.

#### 2.6.1.5 Every page carries a key: the shell has the site's own

Found 2026-10-23 looking for a source more reliable than the full
render. The shell WU mostly serves carries no request URLs, and does
carry a config blob, `const data = {"API_KEY":"..."}`, beside other
32-hex values. Each was tried once against the station endpoint: the
`API_KEY` value answered 200, every other one -- a payment page id, an
ad script, a place id, the advertising key of sec 2.6.1.3 -- 401. The
`API_KEY` value is a different key from the request URLs' one, and it
answered on every endpoint this program calls: the station's current
and history, hourly, fifteen-minute, point current, and both discovery
endpoints. (A 400 from `location/near` in the first pass was the
`units` parameter those two refuse, recorded in `client.cpp`.)

**Twenty spaced fetches of four pages, and every one carried one of the
two keys:** the full render the URL key, every shell and every 404 the
site key. So the key page's unreliability of the last two sections was
never the pages lacking a key -- it was this program reading one place
in them, and throwing away the bodies of 404s.

Two changes, then. `extract_key` takes a request URL's key first and
otherwise the blob's field named `API_KEY` and no other, since the
blob's other values are exactly the plausible strings sec 2.6.1 refused
it for. And the body of an HTTP error reply is read rather than
discarded, on both transports -- WU's 404 page carries the site key
like any other -- while a reply that never reached a server is still a
transfer failure.

**Measured cold** -- four publisher rounds, each with no stored key, the
same test that managed one in four an hour earlier: four in four, each
on its first page, three with the URL key and one with the site key, six
WU requests a round. `test_client` holds the extractor to the real
shell's layout: the site key taken, the URL key preferred where both
are present, and nothing taken from the blob's other names; disabling
the site-key branch failed it.

### 2.6.2 The three traps

Each of these was found by inspecting real responses, and each would
produce a *plausible wrong graph* rather than an error.

- **Time is not represented the same way.** `hourly` and the historical
  endpoints carry `validTimeUtc`; **`fifteenminute` carries only
  `validTimeLocal`**, an ISO 8601 string with an offset. The band with
  the finest resolution is the one with no epoch field.
- **Order is not the same.** `conditions/historical/hourly/1day` comes
  back **newest-first**; the forecast series ascend. Plotted unreversed
  it draws a mirror image of the last 24 hours, which looks like weather.
- **Rain is a different quantity per band.** `fifteenminute` gives
  `precipRate` (a rate), `hourly` gives `qpf` (accumulation over the
  step), and `conditions/historical` gives `precip24Hour` (a running
  24-hour total, not a per-step value at all). Drawing these on one rain
  axis without converting is comparing three different measurements.

### 2.6.3 Two response shapes, so two parsers

The v3 endpoints are **column-oriented**: parallel arrays of equal
length, one per field, indexed positionally. The v2 PWS endpoints are
**row-oriented**: an `observations` array of objects, each nesting its
values under a unit-system key (`metric`, `imperial`).

They are not variations on a theme, and code that tries to be both is
worse than two small readers.

### 2.6.4 The nowcast is the least safe of them

`/v3/wx/forecast/fifteenminute` answers with the scraped key, and it is
the only source found so far for the sub-hourly band the brief calls for.

**It was not called by either wunderground.com page observed** -- the
forecast page or the map. That is not proof it is never used anywhere on
the site, but it does mean the endpoint most important to this project
is one the site does not visibly depend on. An endpoint the site does
not exercise can be withdrawn or re-scoped without the site breaking,
which is exactly the failure nobody would see coming.

**Sec 2.7 is therefore not a hedge, it is the plan.** Another provider
supplying sub-hourly precipitation is the insurance on the single most
important band, and it should not wait for the day this stops answering.

### 2.6.4.1 Re-measured against live responses, 2026-08-28

The reader's fixtures are hand-written from our understanding of WU's
shapes, which is one witness: they prove the arithmetic and cannot prove
the format. So the three responses were captured live and their field
names compared against what the reader asks for.

**Every field each product needs is present.** hourly answers with
`validTimeUtc`, `temperature`, `qpf`, `precipChance`, `windSpeed`;
fifteenminute with `validTimeLocal`, `temperature`, `precipRate`,
`precipChance`, `windSpeed`; history with `epoch`, `metric`,
`observations`, `tempAvg`, `precipRate`, `windspeedAvg`, `tz`. Nothing
the reader names is missing and nothing it needs has been renamed.

**The nowcast still carries no `validTimeUtc`**, so sec 2.6.2's awkward
case stands -- local time with an offset is the only clock that band
has. This was briefly and wrongly thought to have changed, by a probe
that truncated its own output with a `[:14]` slice and hid the field
from the list of absences. The instrument, not the endpoint.

**The nowcast carries `snowRate`, and the reader ignores it.** That
sounds like a barbecue program that cannot see a blizzard, and it is
not: `bbq_grill_score` is MULTIPLICATIVE and `cold_zero_c` is 5 C, so
any hour cold enough to snow already scores zero on temperature and
takes the whole window with it. Snow is excluded by cold rather than by
precipitation. Recorded because the question looks like a defect and is
not, and somebody will ask it again.

The other unused fields are the same kind of thing: `relativeHumidity`,
`temperatureFeelsLike`, `windDirection`, `precipType`, `wxPhraseLong`.
None is wanted by the grilling score as sec 7 defines it.

### 2.6.5 The station is chosen by the user and pinned

The observed band (sec 2.6) is per-station: `/v2/pws/history/all` takes a
`stationId`, of the shape `ISTOCK822` as observed on a real page.

**Settled: the user picks the station, and it is pinned in config. It is
never auto-selected and never silently changed.**

The alternative -- resolve the nearest station to the current geocode on
each refresh -- is the tempting one and it is wrong, for the same reason
sec 2.4 exists. A nearest-station lookup means the graph's *provenance*
moves without the display changing: today's observed curve comes from a
garden two streets away, tomorrow's from an airfield, and both are
labelled the same. That is not a stale reading, it is a reading of
somewhere else, and it is even harder to notice.

Pinning also matters because personal weather stations are personal. A
station is somebody's hardware in somebody's garden; it goes offline,
gets moved, or reads badly in ways the owner knows about and a nearest
lookup does not. A user who has chosen theirs has chosen it for reasons
the program cannot reconstruct.

#### 2.6.5.1 The compressed variant is stale, and that is where the archive went

The archive stopped advancing. Every band answered, every status was
200, nothing was reported missing, and the store simply stopped gaining
rows -- the phone sat at one observation from 00:09 local for five
hours, and a fresh fetch into an empty store produced 80 rows with a
17.6-hour hole in the middle.

**One header explains it.** The same URL, the same key, a minute apart:

    Accept-Encoding: identity   288 observations
    Accept-Encoding: gzip        78 observations, ending 17 hours earlier
    gzip + Cache-Control: no-cache   78, unchanged

A CDN varies its cache on `Accept-Encoding`, and the compressed entry
for these history URLs is served long after it has gone stale. Qt asks
for gzip by default, so the program was handed a fraction of each day
and had no way to know: a short response is not an error, and 78 rows
parse exactly as well as 288.

Asking for identity restores it -- one fetch into an empty store now
gives 337 samples with no gaps, running to two minutes ago.

**Every comparison made while chasing this was confounded, and that is
the lesson worth more than the fix.** `curl` was used all evening as the
control -- "curl gets 200, the app gets 404", "curl gets 288, the app
gets 78" -- and curl does not request compression unless asked. So the
control and the subject differed in the one variable that mattered, and
each measurement pointed at whatever else was to hand: the network, the
user agent, the TLS stack, the phone. Sec 2.6.1.2's diagnosis stands on
its own evidence, but the reasoning that reached it was built on a
control that was never comparable.

The rule this earns: **when a probe and the thing it probes are
different programs, list what differs before trusting the difference.**
Two clients agreeing tells you little; two clients disagreeing tells you
only that they are two clients.

The test asserts the REQUEST rather than a response. The fault is in
what is asked for, and a test that fetched would be asking a cache what
mood it was in.

**The other two providers were checked and are not affected**, which is
why the header is set on the WU client alone rather than swept across
the program. Measured the same way, identity against gzip:

    met.no nowcast      23 timesteps both, 02:25Z .. 04:15Z both
    open-meteo hourly   72 timesteps both, same first and last

Freshness was compared as well as length, because length is exactly what
the WU variant got right -- 78 rows and 288 rows are both plausible
documents, and only the timestamps say which one is a week old. A
provider that answers identically to both is one this does not need to
cost bandwidth on.

#### 2.6.5.2 Today was frozen at midnight, and the degrees were ours {#observed-today}

Status:  settled 2026-12-20
Decides: observed-today

**Every answer of `/v2/pws/history/all` may be kept a day**
(`Cache-Control: max-age=86400`), and a date asked for shortly after
midnight holds a row or two. So the first request of the day, by anybody
with the same key and the same parameters in the same order, was the answer
to all of them until the next midnight. The publisher on dl180g6-01 asks
every five minutes, and so do the applets, with one spelling. Found
2026-12-20 in its log: eleven stations, in Stockholm, Lund and California,
each "behind" by exactly the time since its own midnight. Asked at once:

    our spelling, identity        1 row, 00:04 local; expires 00:10
    our spelling, gzip          224 rows, to three minutes ago
    another order, identity     224 rows, to three minutes ago

That is also what sec 2.6.5.1 measured as "the compressed variant is
stale", sec 12.13 as "today is not in the archive yet", and sec 16.79 as
the endpoint being hours behind. Each saw one entry of a cache and named
something else that differed. **Where two requests disagree, read the
caching headers of both before anything else.**

**Today is asked of `/v2/pws/observations/all/1day`**, the station's own day
so far, the same rows field for field, kept 15 minutes. A day that has ended
still goes to `history/all`, where a day's keeping does no harm. Our other
endpoints were looked at the same evening: none may be kept over 8 minutes
but discovery's.

**And the whole degrees were our request's.** `numericPrecision=decimal`
gives tenths for temperature and wind from every endpoint under `/v2/pws/`:
3.7 where the same row said 4. Nothing here had ever asked for it, so the
staircase of sec 3.11.2.2, the rounding floor of sec 16.94 and the
half-hour smoothing that hides both were answers to a missing parameter. The
forecasts' endpoints refuse it with a 400 and stay in whole degrees. The
archive's columns and the wire (0.1 C) carried tenths all along; what was
stored before this stays as it came.

IJOHAN69 over the same two days, an empty store, a minute apart: 234 samples
and a hole of four and a half hours before, 513 and none after.

#### 2.6.5.3 A station's day ends at its own midnight

Found 2026-12-20 by reading what else judged a day. The device's clock said
which day was yesterday and where today began, so away from the station's
zone both were wrong. Read in Thailand, a Stockholm day was asked for at
18:00 its own time, and the answer, two thirds of a day, was kept for the
next 24 hours (sec 2.6.5.2); and in the Thai morning a whole day that had
ended was a station silent for hours. The publisher serves stations of any
zone from one clock.

The zone is in every reply of a station's, and is kept beside the archive as
`zone/<station>`, so that the first request after a start has it as well.
Until a station has answered once, the device's stands in.

#### 2.6.5.4 Two roundings of one forecast

The forecasts' endpoints refuse `numericPrecision` (sec 2.6.5.2), and whole
degrees Celsius draw a staircase on the one curve the program is for. The
same forecast in Fahrenheit is the same value rounded another way: each says
an interval, 1 C wide and 0.56 C wide, and the value lies in both. The
middle of the overlap is off by at most 0.28 C and by less than half as much
on average as the whole degree is. Stockholm, 2026-12-20: 4 4 4 4 4 5 5 5
became 3.9 4.3 4.3 4.3 4.3 4.6 4.6 5.0.

So the hourly forecast and the nowcast are asked for twice, and only the
temperature is taken from the second: rain in hundredths of an inch and wind
in miles an hour are coarser than what the first has. The two are
matched by the hour, since the caches keep them apart and one often begins a
step after the other: matched by place, the whole refinement was lost for
some minutes of every quarter hour, seen on the test host of 0.82-001. Where
a quarter of them do not overlap the first stands as it came; so it does
where the second fails, which costs the round nothing.
Two issues a moment apart differ in a few hours, and those keep the whole
degree.

**The cost is five requests an hour more for a station**, against the 2000
the server allows itself and the 241 it spent. Rejected: asking in
Fahrenheit alone, which would pay for the temperature with the rain.

### 2.6.6 What follows from pinning

- **Discovery is a separate, explicit act.** Finding candidate stations
  is a picker the user opens, not something that runs on refresh.
  `/v3/location/near` is for that moment and no other. A refresh path
  that can discover a station is a refresh path that can change one.
- **A pinned station that stops reporting is said, not replaced.**
  Substituting a neighbour would be the sec 2.4 failure wearing a
  helpful face. The observed band goes absent, and absent is drawn as
  absent.
- **The observed band is optional.** No station configured is a normal
  state, not an error: the nowcast and hourly bands are geocode-based
  and need no station at all. The graph works without it and says which
  band is missing rather than showing a gap and hoping.
- **Config lives where Qt puts it** --
  `QStandardPaths::AppConfigLocation`, which is `~/.config/bbq-predictor/`
  on this platform, in INI through `QSettings`. This is the project's
  first configuration of any kind, so it sets that location for
  everything after it. Implemented in `src/model/settings.cpp`; see sec
  2.6.8 for what the command line does to it, and sec 0.1 for what a
  rename does to it.

### 2.6.7 The geocode derives from the station, with an override

Pinning a station introduces a second setting that can disagree with it:
the observed band is keyed by `stationId`, the nowcast and hourly bands
by `geocode`. Nothing structural stops a config naming a station in
Stockholm against a forecast point in Gothenburg, which would draw two
places on one axis without a word.

**Settled: the geocode is derived from the pinned station's own
coordinates. An explicit override exists, and when set it wins.**

So there is one setting to make in the normal case, and the two cannot
drift apart by accident -- only by somebody saying so.

### 2.6.7.1 The derivation needs no extra request

**Verified 2026-08-07 against a real response.** Every row from the PWS
endpoints carries its own metadata alongside the observation:

| Field | Example | Use |
|---|---|---|
| `stationID` | `ISTOCK822` | echoes the pinned station back |
| `lat`, `lon` | `59.339`, `18.055` | the derived geocode, to 3 decimals |
| `tz` | `Europe/Stockholm` | the station's IANA zone |

The band that needs the station therefore *supplies* the coordinate the
other bands need. No lookup endpoint, no second round trip, and no
separate place for the answer to go stale.

`tz` is a bonus worth noting rather than a requirement: sec 2.6.2's
awkward case is `fifteenminute` arriving as local time. Its offset makes
it parseable without help, so this is not load-bearing -- but a real
IANA zone for the station is better than an offset for anything that has
to name a time to the user.

### 2.6.7.2 Cache the derived geocode, do not re-derive on demand

Deriving from the observation response creates an ordering problem if
taken literally: the forecast bands need a geocode, the geocode comes
from the PWS response, so a cold start would have to fetch the observed
band first and make the other two wait behind it.

**So the derived geocode is stored in config beside the station**,
refreshed whenever the PWS responds with a different one. It is a cache
of a derivation, not a second source of truth, and the station remains
the thing the user chose.

This also keeps sec 2.6.6's promise honest. A station that is offline
yields no observation and therefore no coordinate -- but the cached one
is still there, so the nowcast and hourly bands keep working while the
observed band is reported absent. Re-deriving on demand would have made
a dead station take the whole graph down with it, which is precisely
what "the observed band is optional" was supposed to prevent.

### 2.6.7.3 An override must be visible

The override exists for a real case: somebody wanting a nearby station's
readings against a different forecast point, which is reasonable when
the nearest good station is not where you are.

**When it is set, the display says so.** An override that is silent
recreates the exact failure this section removed -- two places on one
axis with nothing to say which is which -- and the fact that a user
opted into it does not make the graph less misleading six months later.
Deliberate is not the same as remembered.

### 2.6.7.4 The cache has an in-memory half, and it was not being dropped

Sec 2.6.7.2 caches the derived coordinate in the config file, and
`bbq_settings::set_station` removes that cache the moment the station
changes -- for the reason 2.6.7 gives, that a coordinate belonging to
one station must never be used with another.

**The running feed kept its own copy, and nothing dropped that one.**
Changing the station in the window wrote the new id, cleared the cache
on disk, and left `m_latitude`, `m_longitude` and `m_have_geocode`
holding the previous station's garden. The refresh that followed
immediately aimed the radar, nowcast, extended and hourly bands there
while the observed band read the new station: two places on one axis,
which is precisely the failure this whole section exists to prevent, and
it survived because only half the state was being invalidated.

It compounded. The observed handler derives a coordinate only when it
does not already have one, so with the stale one still held the new
station's coordinate was **never learned** -- not for the rest of the
session, and never written back to the cache either. A restart was the
only thing that fixed it, and a restart made it look like it had never
happened.

The fix is to say where a coordinate came from. One chosen by
configuration -- `geocode_override`, or `--geocode` -- is **pinned**: it
belongs to no station and no station change may discard it. One derived
from a station, including the config cache that was derived from one
earlier, is not, and goes when the station goes.

`has_geocode()` is public so the distinction is assertable from a test
rather than only reasonable in the source, and `test/test_feed.cpp`
asserts all three cases: derived does not survive, pinned does, and
re-setting the same id changes nothing. That last one matters because
the field writes on `editingFinished`, which fires when the box merely
loses focus -- treating that as a change would throw away a good
coordinate every time somebody clicked past it.

#### 2.6.7.5 Freshness is about a place, and the place can move

Dropping the stale coordinate (sec 2.6.7.4) was half the repair. The
other half is that every forecast band carries a freshness interval --
fifteen minutes for the nowcast, an HOUR for the hourly band -- and
those intervals answer "has the weather here changed since we asked".
They say nothing whatever about a different here.

So changing the station left the graph drawing the OLD town's forecast
until each timer ran out on its own, while the observed band beside it
already described the new one. That is the two-places-on-one-axis
failure of sec 2.6.7 arriving by the clock instead of by the
coordinate, and the earlier fix could not see it because it was looking
at the coordinate.

A real move now forgets the freshness of the bands that are asked for
BY COORDINATE -- nowcast, hourly, current-by-point, radar and extended
-- so the next round re-asks immediately. The station-keyed products
need nothing: `refresh()` re-fetches them unconditionally.

**Only a real move counts.** `set_geocode` is also how a coordinate
DERIVED from an observed response is stored, which happens on most
fetches, so resetting unconditionally would re-fetch every band every
time. The coordinates are compared before they are stored.

The backfill has its own reset for its own reason (sec 12.13): its
interval is a statement about yesterday's data rather than about a
place, and that reasoning fails on a station change too -- a different
station has a different yesterday.

**Both resets are covered since 2026-10-25**, by
`a_move_forgets_only_what_was_asked_by_coordinate`. This said neither
was, because the scheduling state had no observable handle. But
`test_feed` is a friend of the feed and can read the freshness record
itself, with no network. Re-storing the same coordinate forgets
nothing. A real move forgets the five coordinate products and keeps
the two station ones and the backfill. A station change forgets those
two and the backfill, and drops an unpinned coordinate but not a pinned
one. Each half, sabotaged, fails it. The station half also had a test
already, `a_new_station_has_never_been_asked` (sec 14.9), which this
paragraph never caught up with.

#### 2.6.7.6 The station corrects a derived coordinate it contradicts

**This machine's config held ISTOCK822's position beside
`station=ISTOCK877`**, written 2026-09-11 and found 2026-11-24 by the
session that set up vibes.se's server: `derived_geocode="59.3390,18.0550"`,
3.6 km from ISTOCK877's 59.3225,18.1112. `set_station` drops the cache on
a change and has since 83b951e, so the station line was most likely
edited by hand, which nothing can see. What made it permanent was the
handler: it learned a coordinate only when none was held, so a wrong
cache was read back every start and never questioned. The forecast
bands were aimed 3.6 km from the observations for ten weeks.

So the observed reply now checks an unpinned coordinate against the
station's own position, and replaces it when the two differ by more than
0.001 degrees (about 100 m; the cache keeps four decimals, about 10 m,
so a cache read back from disk is never a move). The replacement goes
through `set_geocode`, so the coordinate's bands are refetched, and is
written back to the cache. A pinned coordinate -- the override or
`--geocode` -- is the configuration's, and the station has no say over
it. `the_station_corrects_a_derived_coordinate_it_contradicts` fails
with the old condition put back.

#### 2.6.7.7 A quiet station is placed by the archive

Read on the Fold 2026-12-11, from the report its background fetch left on
2026-12-07: "no geocode, so the forecast bands were never requested".
The station, IENSKE4, had gone quiet, so there was no observed reply to
derive a coordinate from, and none was cached -- while the same archive
held the station's position from discovery. vibes.se supplied the bands
that day; with it away as well there would have been no forecast at all.

`refresh()` takes the position from the archive when nothing else has
given one, since the window, the background fetch and the publisher all
pass through it. Not pinned, so the station's own reply still corrects
it (sec 2.6.7.6). `a_quiet_station_is_placed_by_the_archive` fails with
the call removed.

### 2.6.8 The command line overrides the run, not the configuration

`--station` and `--geocode` win for the run they are given on and
**write nothing**. Trying a different station therefore leaves the
configured one alone, which is what an override should mean.

That has one consequence worth stating, because getting it wrong was a
real defect rather than a hypothetical. The geocode derived from a
station (sec 2.6.7.2) is cached in config -- but only when the station
in use is the CONFIGURED one. An override run that cached its
derivation would file one station's coordinates against a config naming
another, and the next argument-free run would place the forecast bands
at a station it was not reading. Two places on one axis, arriving
through the door sec 2.6.7 had bolted.

Changing the station clears the cached coordinate for the same reason,
rather than leaving the previous garden's location behind it.

The station is editable in the window as well as in the file. A tray
applet whose one required setting can be given only on a command line
is one nobody can configure from the thing they are looking at.

### 2.7 More than one provider, with Weather Underground first

**Settled: the fetch layer is multi-provider from the start.**

This was previously open, and the open version framed it as a *fallback*
-- WU-shaped code with a seam bolted on for the day the scrape breaks.
That framing was wrong and is recorded here so it does not come back.
What is wanted is a program that draws these graphs from whoever can
supply them, with WU first among several rather than the one true source
with an escape hatch.

The difference is not academic. A fallback seam gets the WU response
shape baked into everything above it, and every later provider is
translated into WU's vocabulary whether or not that fits. Designing for
several from the beginning means the internal time series (sec 3) is the
project's own, and every provider -- including WU -- is a translation
into it.

**Priority is real, though, and it is not a tie.** WU comes first: it is
what the brief asked for, it is what gets implemented first, and where
providers disagree about what to show, WU wins until something says
otherwise.

### 2.8 What makes something a candidate provider

**The graphs are the criterion.** This is not "support many weather
APIs" -- most of them offer a three-hourly forecast that would make the
graph worse, and adding one would be work spent making the product less
of what it is for.

A provider earns its place by supplying data at **comparable resolution
to what sec 3 asks for**: sub-hourly precipitation, hourly temperature
out several days, and ideally observed history. Anything that cannot
feed a graph of this quality is not a candidate, however convenient its
API.

**Two were measured on 2026-08-07 and one is now in use** -- see sec
2.9. What follows was the candidate list; the measurements are below
it.

| Provider | Why it is here | To verify |
|---|---|---|
| Weather Underground | The brief. First, per sec 2.7 | Endpoints (sec 2.6) |
| MET Norway | Free, no key; nowcast is radar-based and sub-hourly, with its best coverage over the Nordics | Nowcast area and cadence; the mandatory identifying User-Agent, which they enforce |
| Open-Meteo | Free, no key; publishes sub-hourly series for Europe and North America off high-resolution models | Which regions genuinely get sub-hourly, and the licence terms for the intended use |
| SMHI | Sweden's own, open and key-less | Measured 2026-12-11: `snow1g` is hourly, then coarser, so it adds nothing here |

Two things to keep in mind while evaluating. **A provider with clean
terms is worth more than a marginally better curve**, since WU already
supplies the compromised path and a second one adds nothing. And a
provider's *coverage area* is part of its resolution: a five-minute
nowcast that stops at a border is hourly everywhere else.

### 2.8.1 What they actually deliver, measured

| Source | Cadence | Span | Rain | Wind | Key |
|---|---|---|---|---|---|
| MET nowcast | **5 min** | 1.8 h | `precipitation_rate`, **mm/h** | m/s | none |
| MET locationforecast | 60 min | 9.8 days | accumulation per hour | m/s | none |
| Open-Meteo 15-min | 15 min | **7 days** | accumulation | -- | none |
| Open-Meteo hourly | 60 min | 7 days | accumulation + probability | **km/h** | none |
| WU nowcast | 15 min | 7 h | `precipRate`, mm/h | km/h | scraped |
| WU hourly | 60 min | 15 days | `qpf` accumulation | km/h | scraped |

Three findings worth having.

**MET's nowcast beats WU's on resolution and loses on span** -- five
minutes against fifteen, but under two hours against seven. That is not
a better provider for one band, it is a different band, and sec 2.9
treats it as one.

**Open-Meteo publishes 15-minute data for seven days**, which is
neither WU nor MET's shape and covers the gap between them. It also
returns wind already in km/h and names the location's IANA zone in the
response, both of which this project had to work for elsewhere.

**Neither needs a key or breaks any terms.** Sec 2.2's compromise buys
nothing that MET does not give away for the first two hours, which is
worth knowing when the scrape eventually breaks.

### 2.9 MET Norway serves the radar band

**In use.** The sub-hourly band that sec 2.6.4 called the least safe
thing in the project now has a second, cleaner source -- and it was the
band that most needed one, since WU's fifteen-minute endpoint answers a
scraped key while being called by none of WU's own pages.

### 2.9.1 A second band, not a replacement

The first attempt substituted MET for WU's nowcast, and that was a
**regression dressed as an upgrade**: it traded four hours of
quarter-hour data for hourly, because MET reaches under two hours where
WU reaches seven. Caught by looking at the ribbon and seeing the fine
band end early.

So `nowcast_fine` is its own band at its own priority, above the
ordinary nowcast where they overlap and silent where MET does not
reach. The ribbon now runs radar, then nowcast, then hourly.

### 2.9.2 It is absent, not missing

The radar band is deliberately left out of sec 2.6.6's missing-band
report, and a MET failure is not announced as a band failure either.

It is a bonus where the provider reaches and simply does not exist
elsewhere, so reporting it would put a permanent complaint on the
display of everybody outside its coverage -- and the whole point of
naming a missing band is that the name means something.

### 2.9.3 The agent tells the truth here

MET requires clients to identify themselves contactably and blocks the
generic ones. That is a condition of a service given away free, so it
is met honestly -- where sec 2.2's scraper wears a browser's agent
because that whole path is already the compromised one.

A provider reached legitimately gets a truthful agent. The two live a
few files apart and the difference between them is the point.

### 2.10 Open-Meteo serves the extended band

**Quarter-hourly out to a week.** It covers the ground neither other
provider reaches at a useful resolution: MET's radar stops under two
hours, WU's fifteen-minute band at seven, and after that the choice was
sixty-minute steps or nothing.

It is complete, which was checked before it was designed around. Its
fifteen-minute series carries temperature, precipitation, wind AND
probability -- so a band that outranks the hourly one does not quietly
drop the fields sec 7 scores on. A band that wins by cadence and loses
by content would have made the forecast worse while looking sharper.

Priority sits under the ordinary nowcast, which shares its cadence over
a range aimed at the near term, and over hourly, which is what it
exists to replace.

### 2.10.1 It reads the clock the hard way

Open-Meteo's stamps are LOCAL and carry no offset -- `2026-08-07T00:00`
and nothing more -- so they cannot be read without the zone the response
names separately. An unreadable zone therefore discards the band rather
than falling back to anything: read in the wrong zone the whole series
shifts by hours while looking perfectly valid.

They are converted through the IANA zone rather than the single
`utc_offset_seconds` the response also offers. A fixed offset is right
until a daylight-saving change and silently an hour out afterwards, and
this series runs seven days -- long enough to contain one.

`timezone=auto` is requested deliberately for that name. Without a
pinned station this is the only provider here that supplies a real zone
rather than the bare offset a WU forecast implies (sec 3.12.1).

**An empty zone name is rejected before the zone is constructed, and
that order is the whole of it.** `QTimeZone(QByteArray(""))` does not
produce an invalid zone -- it produces the LOCAL one and reports itself
valid. So a response with a missing or empty `timezone` would have been
read in the viewer's clock, silently shifting the whole series and
putting back the exact defect sec 3.12.1 removed, in the one provider
whose stamps carry no offset to contradict it.

A wrong name is caught by `isValid`. An absent one is caught by
nothing, which is why it is caught by hand. **Found by a test on its
first run** (sec 5.2.2).

### 2.10.2 It closed a hole nobody asked it to

Sec 3.9.4 left the observed band's lag uncovered -- the stretch between
the station's last delivered row and now -- on the grounds that the
next refresh fills it. On the day this landed that lag was **four
hours**, and the extended band covers it.

That is modelled data standing where measured data has not arrived yet,
which is a real thing to be aware of rather than a free win. It is
acceptable here only because the ribbon names the band: the graph says
"extended" across that stretch, so nobody is being shown a model and
told it is a measurement. Sec 3.3's ordering still holds where both
exist, since observed outranks it by a wide margin.

### 2.10.3 The diagnostic runs through the feed, and reads the config

`--fetch-once` drives `bbq_wu_feed` rather than the WU client, so it
exercises every provider the application does and reports each band
beside the provider that supplied it.

It did not, for two commits. It predated the feed, drove the WU client
directly, and carried its own copy of the band dispatch and the geocode
derivation -- so it checked four Weather Underground products, neither
of the other two providers, and a second copy of an orchestration that
had moved on. **A check that no longer inspects what the application
does** is the vacuous pass this project refuses everywhere else,
arriving in the tool meant to catch it.

Driving the real thing also deleted a hundred lines. Two copies of an
orchestration are two things to keep in step, and the one nobody runs
is the one that drifts.

It reads the configuration too, in the same order the window uses (sec
2.6.8). It did not at first, so it announced "nothing configured"
against a config file with a station in it -- the same divergence
between check and application, arriving again in the same tool one
commit after being removed from it. Found by running it after the
rename, with nothing but the config to go on.

### 2.10.4 The quarter-hourly claim was false here

**This band was quarter-hourly for three commits and should not have
been.** At this project's station, Open-Meteo's `minutely_15` is
interpolated from its own hourly data.

The provider says so, and then its API proves it. The documentation
states that fifteen-minute data comes from HRRR over North America and
from ICON-D2 and AROME over central Europe, and is **interpolated from
hourly for other regions**. Asking the API for `models=icon_d2` settles
which side of that line a location falls on:

| Location | ICON-D2 |
|---|---|
| Berlin | 192 points, all present |
| This station, 59.34 N | HTTP 400, "No data is available for this location" |

**Why it matters more here than it would elsewhere.** The graph marks
real samples, and sec 3.11.3 makes those marks the thing that keeps a
smoothed curve honest -- the dots are the data and the line between
them is drawn. Quarter-hourly points that nobody modelled are not data,
so marking them puts dots on the graph at instants no forecast ever
described. That is the failure this project has spent its whole life
refusing, arriving through a provider's convenience feature.

So the band takes the hourly block, and its priority moved below WU's
hourly band, since two bands of one cadence are a tie and sec 2.7 gives
those to WU.

### 2.10.4.1 What the measurement could not do

Worth recording because the reasoning was sound and the method still
failed.

Comparing the two blocks -- does a fifteen-minute point sit on the
straight line between its neighbouring hours? -- looked decisive and is
not. Open-Meteo composes each block from whichever model suits it, so a
deviation means the blocks disagree rather than that the finer one has
structure, and an agreement means either derivation or genuinely smooth
weather. On the day it was run, Berlin *inside* the ICON-D2 domain and
this station *outside* it both came back at rounding level, because the
weather was calm in both. **A controlled comparison with a real control
still could not tell them apart.**

Precipitation is worse: an hourly accumulation split four ways is not
the linear interpolation of consecutive hours, so it deviates whether
or not anything was modelled.

What settled it was asking the provider which model covers the point --
a question with an answer, rather than a statistic with an
interpretation.

## 3. The graph is the program

The single hardest thing in this project, and it is a data problem before
it is a drawing problem.

**One continuous time axis carrying three sample rates from three
sources:**

| Band | Cadence | Relative to now |
|---|---|---|
| Observed / historical | 5 min from a PWS (sec 2.6) | behind |
| Nowcast precipitation | 15 min | next 7 hours |
| Hourly forecast | hourly | out to 15 days |

Those are the measured figures from sec 2.6, not aspirations. The
observed band is the *finest* of the three at 5 minutes, which is the
opposite of what was assumed when this section was first written.

All four resolution axes were asked for explicitly, including visual
density as a goal in its own right -- the WU chart aesthetic, not merely
the underlying sample rate.

Two things follow:

- **The compositing model comes before any painting.** The joins between
  bands must not read as joins, which is a resampling and alignment
  question, not a pen-width question. It is sec 3.1 to 3.7.
- **Normalising is the first thing the model does, and it is not
  cosmetic.** Sec 2.6.2 measured what arrives: one band with no UTC
  field, one in reverse order, and three different rain quantities --
  a rate, a per-step accumulation, and a running 24-hour total. The
  internal series stores one representation of time and one of rain, and
  every reader converts into it. A band that reaches the graph still
  carrying the provider's spelling is the bug that draws a believable
  wrong picture.
- **The forecast is a plain time series**, kept free of presentation
  concerns, so that something can later score over it (sec 7) without
  reaching into a widget.
- **The time series is the project's own, and providers translate into
  it** (sec 2.7). Not WU's response shape with other providers bent to
  fit -- WU translates into it exactly as the others do, and is not
  privileged by the data model even though it is privileged by priority.

A band and a provider are **not the same axis**. Three bands and several
providers means the bands need not all come from one place: the best
available nowcast and the best available hourly forecast may be two
different services, and the compositing model has to survive that rather
than assume a single source per graph.

That is a reason to design it now rather than discover it later. It is
also a reason the joins matter more than they would otherwise: a seam
between two bands from one provider is a resampling artefact, while a
seam between two providers can disagree about the actual weather.

### 2.10.5 Where a model is genuinely quarter-hourly, it is taken

Sec 2.10.4 refused `minutely_15` because outside a few domains it is
hourly data at a finer spacing. Inside them it is not. HRRR over North
America, and AROME and ICON-D2 over central Europe, forecast every
quarter hour themselves, so a user there had a finer forecast available
and got hourly between WU's seven hours and the sixteenth day. That is
the graph, which is the program (sec 0), left coarser than its data.

**Asked of the provider, as sec 2.10.4.1 says the question has to be.**
Measured 2026-11-13:

| Place | HRRR | AROME France HD | ICON-D2 |
|---|---|---|---|
| Berlin | 400, no data here | 248 quarter hours | 248 |
| Paris | 400 | 248 | 248 |
| Denver | 216 | 400 | 400 |
| Stockholm, this station | 400 | 400 | 400 |

Each model is asked separately, in that order, finest first where two
overlap. Asking for several in one request came back suffixed at
Berlin, unsuffixed at Denver, and refused outright at Stockholm.
`bbq_regional_probe` keeps the answer for the place, including "none",
so a place outside every domain costs three requests once a run, and a
place inside one costs one request a round.

**The regional band, appended to the enum.** The archive stores a band
as its number and the wire gives it code 7, so appending keeps every
stored and published value meaning what it did, and a reader that does
not know code 7 skips the band (`wire/read.cpp`). Priority 120: above
WU's hourly band, since the tie sec 2.7 gives WU is one of cadence and
this is finer, and below both nowcasts, which are closer to the station
or are its provider's own. Its ribbon colour is teal. It is scored and
corrected like the other forecasts.

**Taken only while the model has a temperature.** Past the horizon,
about 54 hours for HRRR and 62 for the other two, the block holds nulls,
and HRRR's rain chance runs the full three days though HRRR forecasts no
chance. That column is filled from elsewhere. Rows stop at the first
missing temperature, so no row past the model's own reach is drawn as
its data. Within the reach, the chance is the provider's column as
given.

**Live, 2026-11-13, with `--fetch-once`:** Berlin got AROME's 248
quarter hours, Denver HRRR's 216, and Stockholm none, drawn hourly as
before. `test_providers` holds the reader, the ranking and the asking.
`test_feed_server` holds that, unreachable, the band settles quietly
like the extended one.

### 3.1 The unit of the model is a span, not a point

    start_utc     epoch seconds, UTC
    duration_s    how long this sample covers
    temperature   optional
    precip_rate   optional
    ...           each field optional independently

**A sample covers an interval rather than marking an instant.** Three
reasons, and each of them is load-bearing rather than tidy:

- The bands have different step lengths (5, 15 and 60 minutes), so
  "the next sample" is not a fixed distance away.
- Rain is a mean over an interval, not a value at a moment (sec 3.2).
- The end of a band's coverage has to be knowable. A band that stops
  at +7 hours has to say so; with bare timestamps the last point is
  indistinguishable from a gap that happens to be at the end.

**The two quantities do not have the same semantics, and that is not
papered over.** Temperature is the value *at* `start`; rain rate is the
mean *across* `[start, start + duration)`. That asymmetry comes from the
data rather than from the model, and hiding it would only move it
somewhere less visible.

Canonical units are Celsius, millimetres per hour, and epoch seconds
UTC. **Every reader converts explicitly, even when `units=m` was
requested.** A units parameter is a request, not a guarantee, and a
silent unit error is the exact failure this project keeps naming: a
graph that is wrong and looks fine.

### 3.2 Rain is stored as a rate

The decision that makes one y-axis possible, and it is not arbitrary.

Sec 2.6.2 measured three different rain quantities arriving. There were
two candidates for what to store:

- **Accumulation per step** (mm) is *extensive* -- it depends on the
  step length. The same weather gives a different number at 5 minutes
  than at 60, so the bands cannot share an axis and every resample
  changes the values.
- **Rate** (mm/h) is *intensive* -- the same weather gives the same
  number at any cadence.

**So the model stores mm/h.** The conversions from what sec 2.6
measured are then almost free:

| Source | Field | Conversion |
|---|---|---|
| `fifteenminute` | `precipRate` | already mm/h |
| PWS history | `precipRate` | already mm/h |
| `hourly/15day` | `qpf` (mm per step) | `qpf / duration_hours` |

Write that division out even though `duration_hours` is 1 today and the
numbers are therefore equal. The day a provider offers a three-hourly
`qpf`, the shortcut is a silent factor of three.

**The honest caveat:** a rate meaned over 60 minutes and a rate meaned
over 15 are the same unit and not the same measurement -- one is
smoothed, and a downpour is flattened by it. Storing `duration_s`
alongside is what keeps that difference visible instead of lost.

**The ICAO historical path cannot supply rain at all.** Its only figure
is `precip24Hour`, a running 24-hour total; recovering a per-step value
means differencing successive samples, which is noisy and breaks at the
daily reset. That path is therefore a **temperature-only fallback**, and
the PWS band is the only real source for observed rain.

### 3.3 Precedence is declared, not inferred

The bands overlap. Nowcast and hourly both cover the next 7 hours, and
observed and nowcast can both cover the last few minutes.

The tempting rule is "the finest resolution wins", and it is rejected.
It is *emergent* -- it would change meaning silently the day a provider
adjusted its cadence, and nothing in the tree would record that the
graph had started preferring a different source.

**Each series carries an explicit priority instead**, and the order is
declared:

    observed  >  nowcast  >  hourly

The first `>` is the load-bearing one. **Measured beats forecast, always
and regardless of resolution.** An observation is what happened; no
forecast should overwrite it because it happens to have finer steps. The
second `>` is a genuine preference between two forecasts and is a
configured number, not a runtime derivation.

### 3.4 The composite is a view, not a merge

**The bands are not flattened into one array.** The composite holds the
series and resolves precedence when drawing.

Merging would be simpler to draw and it destroys the one thing this
project cannot lose: **provenance**. Three separate requirements need
it, and none of them survives a flatten -- sec 2.4 shows staleness *per
band*, sec 2.6.6 reports *which band is absent*, and sec 2.7 has bands
that may come from *different providers*.

A flattened array cannot say "the observed band is missing". It can only
produce a gap, and a gap that means "not configured" is drawn
identically to a gap that means "the station died" and to one that means
"it was not raining". That is the failure this whole document keeps
circling.

The cost is nothing. The bands are 288, 28 and 360 samples.

### 3.5 Never upsample, and downsample rain by maximum

**Never upsample.** Inventing intermediate samples is inventing data,
and an interpolated point is indistinguishable from a measured one once
it is in the array.

Downsample only where pixels are scarcer than samples, and **the
aggregation depends on the quantity**:

| Quantity | Aggregate | Why |
|---|---|---|
| Temperature | mean, or a min/max envelope | it varies smoothly |
| Rain rate | **maximum, never mean** | see below |

A five-minute downpour meaned into an hour disappears. For this program
that is the single most important thing on the graph -- and it is
exactly what sec 7's grilling window would ask about. **Averaging rain
is how a graph tells you the afternoon was dry when it was not.**

### 3.6 Gaps are drawn as gaps

A discontinuity larger than the band's own nominal step is a gap, and it
is **drawn as a break in the curve, never interpolated across**.

Joining two points across an hour of missing data draws a line that is
not a measurement, through a period nobody has any information about.
It is sec 2.4 in miniature.

**1.5 times the nominal step, and it has now been checked rather than
guessed.** Across all six bands from three providers -- 5, 15 and 60
minute cadences, 1086 samples in one run -- the rule reports no gaps
anywhere, which is the correct answer, since none of those responses
had one.

The tightest real case is the observed band, which arrives at 288 and
306 second strides against a 300 second median: a ratio of 1.06 against
a threshold of 1.5, so there is comfortable room before ordinary
jitter would be drawn as a break.

The rule was also suspected of a specific false positive that turned
out not to exist. MET's radar band was believed to coarsen after the
first hour, which would have put a 2x stride inside a band and been
flagged as a gap that is not there -- but measured across a full
nowcast every stride is exactly five minutes, and the belief was an
unchecked claim in a code comment rather than something the provider
does.

### 3.7 What makes a join disappear

Sec 3 asks that the joins not read as joins. The honest reading of that
is **they must not read as artefacts** -- and the way to get there is
not the obvious one.

**A join disappears because normalisation is right, not because it was
blended.** Once both sides are the same quantity, in the same units, on
the same axis, with their interval semantics respected, a continuous
curve is continuous because the weather is. Nothing needs smoothing.

**Any step that survives correct normalisation is information, and is
preserved.** Two providers disagreeing about the next hour is a fact
about the forecast, and the graph's job is to show it.

So there is **no crossfade, no blending, and no offset-correcting a band
to match its neighbour at the seam.** Every one of those invents
agreement that does not exist, which is the same sin as inventing a
sample.

This also gives a debugging rule worth having:

- A seam **within one provider** that survives normalisation is a **bug
  in the normalisation** -- most likely a unit, an interval, or the
  reversed historical series from sec 2.6.2.
- A seam **across providers** is **data**, and leaving it alone is
  correct.

### 3.8 Rendering: QPainter, confirmed by building it

The prior was a hand-painted `QWidget` over QtCharts. **Built, and the
prior held**, so this section now records what trying it taught rather
than what was expected.

The whole widget is one pass that reduces each pixel column to a value,
and then three passes that walk that vector -- rain, temperature, and
the provenance ribbon. Sec 3.5 falls straight out of the reduction: rain
takes the maximum over the column and temperature the mean, in adjacent
lines. There was nothing to fight.

What QtCharts would have fought is not the line but everything around
it: a ribbon under the plot coloured per band, a break in the series
wherever no band covers a column, and a per-column maximum rather than
a point sample. Each is natural in a paint method and each is an
argument with a series-and-axis model.

### 3.8.1 Two defects, both found by looking at the picture

Neither would have failed a test that checked the numbers, and that is
the point of rendering a screen and looking at it.

**The temperature came out as a staircase.** Holding a sample's value
flat across its whole span asserts that temperature is constant for an
hour and then jumps, which is false -- sec 3.1 makes temperature a
value AT an instant, so consecutive points are joined. Rain is the
opposite and stays flat, because it genuinely is a mean across its
span. The same widget therefore draws its two quantities with different
rules, and that is the model being read correctly rather than an
inconsistency.

**The first fix did nothing, for an instructive reason.**
`bbq_series::range` returns samples OVERLAPPING a column, which is
right for rain -- any span touching the column is part of its answer.
But an hourly sample overlaps all thirty of its columns, so the mean
branch always found one and the interpolation never ran. One helper,
two questions, and only one of them was being asked. Temperature now
counts a sample only where its START lands in the column.

### 3.8.2 The palette, measured from WU's own chart

Sec 0 asks for the Weather Underground chart aesthetic. **It was
measured on 2026-08-07 rather than chosen**, and the values are in
`src/graph/forecast_graph.cpp`.

Getting them took three attempts, and the first two failed in ways
worth recording because they say where the answer is NOT.

- **Not in the page or the stylesheet.** WU renders its chart
  client-side from lazily-loaded bundles. The stylesheet holds Angular
  Material framework tokens and nothing about the chart.
- **Not on the hourly forecast page.** That page is a TABLE. The graphs
  WU is known for live on the personal weather station dashboard, which
  is also where this project's observed band comes from -- the brief
  and the data source point at the same page.

With Qt WebEngine available, a throwaway tool rendered the dashboard
and the values were counted out of the pixels:

| Role | Value |
|---|---|
| Plot background | `#ffffff` |
| Alternating three-hour bands | `#f1f7fb` |
| Gridlines | `#e7e7e7` |
| Temperature | `#d5202a` |
| Dew point | `#5b9f49` |
| Precipitation rate | `#87c403` |
| Precipitation accumulation | `#17aadb` |
| Wind speed | `#0053ae` |

Two of them were corroborated independently, which is why the set is
trusted rather than merely recorded. `#d5202a` appears both in the
rendered chart and as a brand token in WU's stylesheet, arrived at by
different routes. And a later capture came out uniformly dimmed by a
modal overlay; inverting that dim reproduced the already-known red and
blue to within one digit, which is what made the precipitation colours
recovered the same way believable.

The alternating bands matter as much as the colours. They are the most
recognisable thing about the chart and the cheapest density cue there
is -- a ruler for the eye that costs no lines.

### 3.8.3 What the palette cost

**Superseded on 2026-08-12 by e8253ed (sec 10.4)**, which added a dark
palette beside this one and follows the desktop or the device. What
follows is the state of 2026-08-07, kept for the trade it records.

**The graph no longer follows the desktop into dark mode.** The colours
were derived from `QPalette` before this and are fixed now.

That is a real trade and not an oversight: a white plot with pale blue
hour bands and a red line IS the aesthetic sec 0 asked for, and a
version of it that inverts on a dark desktop is a different chart. Sec
0 also settles the tie -- where a decision trades graph quality against
anything else, the graph wins.

Worth revisiting if the applet turns out to be used mostly on dark
desktops, which is a question about how people run it rather than one
this document can answer.

### 3.8.4 Dark detection, measured against the shared rule

`harmonization.md` settled four tiers on 2026-08-31, consulted in order
and abstaining rather than guessing: the platform's `colorScheme()`, the
`org.freedesktop.appearance` portal, palette luminance, and the
`kdeglobals` a TDE or KDE 3 desktop writes.

**Measured here rather than assumed.** This tree implements tiers 1, 3
and 4 and cites the rule at the luminance comparison. Tier 4 is the one
that answers on this machine, and it answers correctly: the desktop's
`~/.trinity/share/config/kdeglobals` gives `windowBackground=0,42,78`
against `windowForeground=220,220,220`, and a rendered shot comes back
with a plot pixel of (22, 24, 26). The applet follows the desktop.

That is worth stating because the shots earlier in this project's
records are on a white ground: the desktop was light then and is dark
now, and the same binary produced both. The change of appearance is the
detector working, not drift.

**The consult ORDER here is right, and that is worth stating** because
the shared rule's first relay had it wrong. Tiers are numbered by
authority, not by consult order: the palette-luminance heuristic always
answers -- a palette is either lighter or darker than its text -- so
consulting it third would mean `kdeglobals` never runs at all, on the
one desktop it exists for. This tree asks the platform hint, then
`kdeglobals`, then defaults to light, and uses luminance only as the
comparison INSIDE the kdeglobals test. That is the corrected order
(hydra's `f59301d`) reached independently.

Two further settlements need no change here. The luminance is settled as
the comparison rather than a named constant, partly so that trees
carrying the raw Rec.709 sum -- as `theme.h` does -- need not change
working code to no observable effect. And "follow the desktop's darkness,
never its hue" is already this project's rule: the measured WU colours do
not follow the desktop, which `theme.h` records.

**Tier 2, the portal, is asked since 2026-12-10** (`desktop_portal.cpp`).
It was left out because it needed `Qt6::DBus`, "the dependency says ask";
the terminal view brought that in with qtty (sec 4.4), and the rule itself
says to implement it. It is asked after Qt's hint and before the files,
and its change signal is followed (sec 10.4.1). It answers on a desktop
Qt is not integrated with, such as sway or Xfce; on this machine nothing
serves it, and the files still answer.

**Never waited for.** A portal is started by being asked, and D-Bus waits
25 seconds, so the question is asynchronous: the window opens on what is
known and changes when told. No bus is asked where none is named.

**Not through qtkit**, where the same question lives and is tested,
because it is asked synchronously there. qtkit is vendored for its style
and its flow layout (sec 10.9); its theme is not taken.

Checked with the program and a portal played on a bus of its own, with no
desktop file to fall back on: 1 gives the dark plot, 2 and 0 the light.

**Why any of this matters more here than in a plain widget
application**: Qt's own widgets follow the palette and look consistent
whatever happens. The chart does not. Every colour it paints is chosen
in `palette_for`, so a wrong answer is not a plainer window, it is a
graph drawn in the wrong ground with measured data colours on top.

### 3.9 The hole at now, and the current band

**Found by running the model against live data on 2026-08-07**, not by
reading the endpoint table -- and what it turned out to be was not what
the first look suggested.

The observed band ends when the history endpoint last caught up, and
the nowcast begins at a quarter-hour boundary. Neither is anchored to
the present, so between them sits a hole. When the clock falls inside
it, the graph has nothing to say about **now**, which is the single
most important instant on it.

### 3.9.1 What the hole actually is

Not a fixed gap. **The observed band's lag is variable**, measured at
22 minutes on one fetch and 4 minutes on another a few minutes later,
which points at caching rather than at the station. The nowcast's first
sample is sometimes the current quarter-hour and sometimes the next.

So the hole opens and closes with the clock and with whatever the cache
last served. That is the worst shape a defect can have: a run that
happens to land in covered time reports success exactly as loudly as a
run that is genuinely whole.

**The diagnostic therefore scans rather than probes.** A single query at
now proves nothing; walking the whole composite and reporting every
uncovered interval produces a claim that can be checked.

The scan then produced a false alarm of its own, which is worth keeping
as an example rather than quietly deleting. It stepped a fixed stride
and judged "is now covered" from the stepped boundaries, so it reported
a hole at now while the composite was answering now perfectly well --
the instant had landed in the sliver between the last uncovered step
and the real edge of coverage. The check was wrong about code that was
right. That question is now asked of the composite directly, and only
the hole boundaries carry the stride's error.

### 3.9.2 The fix: a current band

`/v2/pws/observations/current` for a pinned station, and
`/v3/wx/observations/current` for a config with none.

**They are not equivalent, measured rather than assumed.** The station
endpoint carries `metric.precipRate`, an instantaneous rate, which is
what the model stores. The geocode one carries no rate at all -- only
`precip1Hour` and its longer siblings, which are trailing accumulations
and would become a plausible wrong number if divided into a rate for
now. So the geocode fallback yields **temperature and no rain**, which
is exactly what independently-optional fields are for.

Note also that the station's current endpoint spells temperature
`metric.temp` where the history endpoint next door spells it
`metric.tempAvg`. Same API, same quantity, two names.

### 3.9.3 The one place a measurement is knowingly extended

A current observation is an instant, and covering a hole needs a span.
`bbq_current_validity_s` is 15 minutes: the width of the gap it exists
to close, so nothing longer is ever needed and anything longer would
only let a stale reading pose as a fresh one.

**This is a deliberate, narrow exception to sec 3.5**, and it is
written down rather than slipped in. Two things keep it honest:

- **It is capped.** A reading older than the window stops covering
  anything, so it can never quietly paper over an outage.
- **It ranks below the forecast bands** -- priority 150, under the
  nowcast's 200. This looks like a contradiction of sec 3.3's "measured
  beats forecast" and is that rule read precisely: the rule governs an
  instant a band *genuinely* covers, and a current observation
  genuinely covers only the moment it was taken. A forecast made *for*
  the following minutes beats a reading stretched *into* them.

Ranking it there makes the extension provably harmless. The current
band paints only where nothing else reaches -- the hole it was added
for, and nothing else.

### 3.9.4 What it fixes, and what it does not

**Verified on live data, in the failing condition rather than beside
it.** A run with a station pinned caught the observed band lagging 26
minutes, leaving 13:30Z to 13:56Z uncovered by everything else -- and
the composite answered "now" from the current band. The same happens in
a geocode-only configuration, where the nowcast's first sample is still
in the future and the current reading is what sits in the gap.

**It anchors the present. It does not backfill the lag.** The current
reading is a single point at roughly now, so the stretch of time
between the observed band's last row and that reading stays uncovered
-- a hole of up to about fifteen minutes sitting in the *recent past*
rather than at now.

That residual is left alone deliberately. It is genuinely a period this
program has no data for yet, the next refresh fills it as the history
endpoint catches up, and the alternative -- stretching the observed
band's last sample forward to meet the current reading -- is the
inventing-data option sec 3.5 already rejected.

### 3.10 Rain chance is a third quantity, in its own panel

`precipChance` is not a flavour of the rain rate and is stored
separately. **A rate says how hard it would rain; a chance says whether
it will.** Ten percent of heavy rain and ninety percent of drizzle are
different afternoons, and neither number can be recovered from the
other.

It is absent on the measured bands, and correctly so: an observation
has no probability attached, it either rained or it did not. The
independently-optional fields carry that without a special case.

**Drawn in its own panel below the main plot**, sharing the x axis and
the hour banding -- the stacked shape WU's own dashboard uses. A third
line in the main plot would have to hang off one of the two axes there,
which would make a scale mean two things.

Two rules it does not share with the main plot:

- **Fixed 0 to 100, never scaled to what is visible.** A percentage
  means the same everywhere, and rescaling would make a dry day's five
  percent look like a downpour.
- **Downsampled by maximum**, like the rate and for the same reason
  (sec 3.5). A column holding one quarter-hour at eighty percent and
  three at ten is a column where it might well rain; meaning that down
  to twenty-eight hides the spike somebody planning an afternoon is
  looking for.

The colour is WU's rain-family cyan, taken from the accumulation series
on their dashboard. Said plainly rather than left as an implied
measurement: their dashboard plots observations and so has no
precipitation-chance panel to sample, so this is a WU colour used for a
WU-adjacent purpose, not one measured from the thing it draws.

### 3.11 Interpolation, as a choice of methods

**Built.** Four methods in `src/graph/interpolate.cpp`, chosen from a
drop-down that repaints immediately, with the real samples markable on
the curve.

**Some already exists.** The temperature line interpolates linearly
between samples at render time (sec 3.8.1), because sec 3.1 makes
temperature a value AT an instant and a staircase asserts something
false. What is wanted is that generalised and made a choice -- smoother
curves where they are honest, and off where they are not.

### 3.11.1 The rule it must not break

**Interpolated values live in the renderer and never in the series.**

This is the whole of it. Once an interpolated point is in a
`bbq_series`, nothing downstream can tell it from a measured one -- not
the graph, not sec 7's scoring, not a future export. Sec 3.5 forbids
upsampling for exactly that reason, and this feature is the shape most
likely to violate it by accident, because "just fill in the gaps in the
data" is the obvious implementation and the wrong one.

The existing temperature interpolation obeys this: it happens inside
one column reduction and nothing keeps it.

Two more that follow from rules already settled:

- **Never across a gap** (sec 3.6). A curve drawn through missing data
  is a claim about a period nothing reported on, and a smoother curve
  makes it more convincing rather than less.
- **Never across a provider seam** (sec 3.7). A step where two
  providers disagree is information; smoothing it is inventing an
  agreement.

### 3.11.2 The methods

| Method | Shape | Where it is right |
|---|---|---|
| Step | hold each value across its span | a mean ACROSS a span -- rain rate, rain chance |
| Linear | join consecutive samples | a value AT an instant, and when you want no opinion at all |
| Monotone (PCHIP) | smooth, cannot overshoot | the safe default |
| Akima | smooth, local | plateaus beside sharp changes -- this data's actual shape |
| Akima (modified) | as Akima, flatter on flat runs | long runs of equal samples |
| Natural cubic | C2 continuous, smoothest | dense well-behaved data |
| Catmull-Rom | C1 centred difference | what many tools call "spline" |

**Akima earns its place on this data specifically.** A cubic spline
decides every tangent from the whole curve, so one sharp change ripples
outward and wobbles regions that were flat. Akima decides each tangent
from only the four nearest slopes, so a change stays local -- and this
data is exactly plateaus beside fast drops. Rendered side by side, the
natural cubic visibly rings through the stepped evening while Akima
follows it and draws the morning ramp as the straight line it is.

**Two of them can overshoot: natural cubic and Catmull-Rom.** They will
draw a value beyond every sample -- confirmed by building it, when
switching to Catmull-Rom moved the temperature axis from 31/27 to 32/26
to fit numbers nobody reported. Marking the samples does not excuse
that, because the invented extreme sits BETWEEN the marks. They are
kept because they are legitimate choices for well-behaved data and
because seeing what the others avoid is worth something, but neither is
the default.

### 3.11.2.1 A correction, and a warning about names

**What this project called "natural cubic" was Catmull-Rom.** They are
different curves -- Catmull-Rom is a C1 Hermite spline from centred
differences, a natural cubic is C2 and solved from a tridiagonal
system -- and both are now offered under their own names.

The mistake is worth leaving recorded. It produced a curve that looked
plausible under a label that was wrong, which is this document's
recurring failure in a new place: nothing about the picture said the
name did not fit it.

### 3.11.2.2 The steps are in the data, not the curve

Worth knowing before reaching for a smoother method. **Weather
Underground reports whole degrees**, so a slow overnight fall arrives
as a staircase of one-degree drops (its stations in tenths since
2026-12-20, sec 2.6.5.2; its forecasts still so), and no interpolator removes it --
every method here passes THROUGH the samples, so quantisation in equals
quantisation out. Smoothness only changes how the corners are rounded.

Removing it needs an APPROXIMATING method, which does not pass through
the samples at all. That is built and is sec 3.11.4.

### 3.11.3 Marking the samples is what makes it honest

This is the mechanism, and it resolves the tension rather than dodging
it. **Every real sample is markable on the curve**, so a smoothed line
never has to be trusted on its own: the marks say where the data is and
the curve says what is drawn between.

It also settles sec 3.11.1 from a second direction. Interpolated values
have to stay in the renderer, because marking the samples requires
knowing which points ARE samples -- and a series that has absorbed its
interpolation can no longer tell you.

Two things follow for whatever gets built:

- **The method is visible, not just active.** Which interpolation is in
  use belongs where the reader can see it, for the same reason sec 2.4
  puts the fetch time on the display.
- **The gap and seam rules survive every method.** No interpolation,
  however smooth, crosses missing data (sec 3.6) or a disagreement
  between providers (sec 3.7). Those are breaks in the data, not
  roughness in the curve.

### 3.11.4 Rounding, which is approximation and says so

**A separate control, not a seventh curve**, because it makes a larger
claim than any interpolation does: the line stops passing through the
data.

What it is for is the corners. Quantised whole degrees give the curve a
hard knee at every step, and no interpolator softens one -- they all
pass through the samples, so the knee is in the data. Rounding moves
the knots the curve is fitted to, and the corner opens out.

**Local linear regression with Gaussian weights.** A plain weighted
average would be fewer lines and is worse in two ways that matter here:
it flattens peaks, and it bends towards the interior at both ends,
inventing a turn at the edge of the window. Fitting a LINE rather than
a level through each neighbourhood removes both.

Weighted by real distance rather than by neighbour count, because the
bands sample at roughly 5, 15 and 60 minutes -- counting neighbours
would round an hour of the hourly band as hard as five minutes of the
observed one. The window is bounded at three sigma, which keeps it
linear in the sample count rather than quadratic.

**The setting is a duration**, because that is what it means: how wide
a corner may be. Not an abstract strength nobody can reason about.

### 3.11.4.1 What keeps it honest

**The marks do not move.** Rounding is applied to a copy of the knots
that only the curve is fitted to; the columns keep their measured
values, so the sample dots stay where the data is and the readout still
reports what a provider said.

So the curve visibly departs from the dots as rounding increases, and
that gap is the claim being made out loud. A smoothed line with no
marks would be a graph asserting readings nobody took.

### 3.11.4.2 The rounding's reach is a taper, not a cut

The rounding is a local linear fit weighted by a Gaussian, and knots
past three bandwidths were skipped, for speed. But skipping made the
weight a step: just inside the reach a knot weighed exp(-4.5), about
1.1%, and just outside it weighed nothing. Where few knots sit near a
centre, 1.1% moves a linear fit a long way. `test_interpolate` puts a
knot of 100 at the reach beside two zeros, and the zeros came out
-1.84 just inside and 0 just outside.

On the graph it was the rain chance an hour before now, on 2026-10-29,
found with `--sweep` (sec 3.18.6) after the holder asked about it. Every
band said 0% there, and the nowcast's 15% began five minutes after
now. Its first knot sat about ninety minutes from Open-Meteo's -85
minute one, right at the reach, and a pinch moves knots across the
reach on every frame. So the 30-minute rounding pulled the 15% an hour
back into a dry past, and pulled it in and out with the zoom. On the
saved fetch the chance jitter was 408. Widening the reach without limit
brought it to 60; the taper does the same, at 59, and temperature fell
from 12.7 to 0.34.

The weight is now lowered by its own value at the reach, so it reaches
zero there continuously. The work is unchanged, and the shape inside
the reach differs from the Gaussian by at most that 1.1%.

### 3.11.4.3 The curves are fitted past the view's edges

The sweep's chance jitter left after sec 3.11.4.2, 59, sat about three
hours after now, where the nowcast steps from 15% to 3% and 2%. The
cause was the view's edge: the rounding and the curve were given only
the knots in view, so while the right edge was within reach of a
moment, that moment's value depended on where the edge was. It showed
on the screen too, as the line near an edge moving while panning.
`test_view`'s `panning_does_not_change_what_is_drawn_at_an_edge` pans an
hourly series whose chance steps between 40% and 5% by 150 columns: a
moment both views show moved by 31 percentage points and 0.05 C.

`build_columns()` now reduces a margin each side -- three times the
rounding plus three hours, enough for the rounding's reach and for the
two knots each side a curve method reads even on hourly data -- fits
the curves over all of it, and keeps the view's columns. Its cells are
the view's own columns where those are five minutes or wider, and
five-minute cells on the clock's grid where they are narrower, so a
quarter-hour view costs about fifty extra columns a side rather than
thousands. The pan test now agrees to a millionth; on the saved fetch
the sweep scores 6.8 for chance and 0.16 for temperature, against 59
and 0.34. The 144-frame sweep took 0.25 s with the margins and without,
on a machine at load 32, so the cost did not show at that resolution.

**Seen on the Fold with 150552e, 2026-10-29:** the holder reports
panning steady and the edges good.

### 3.11.5 The defaults, and why they are not the safest ones

**Akima, with thirty minutes of rounding.**

Neither is the most conservative choice available, and that is
deliberate. Monotone cannot overshoot and no rounding cannot mislead,
so a timid default would have picked those -- but the graph would then
open on a staircase of one-degree steps, which is an artefact of WU
reporting whole degrees rather than anything the weather did. A default
that shows the reporting instead of the weather is not the safe option,
it is the wrong one.

Akima because the shape here is plateaus beside fast drops, and it
keeps a sharp change local instead of ringing the flat parts around it.
Thirty minutes because that is roughly the width of a quantisation step
at this scale, so it opens the knees without moving the line far from
the dots.

Both are visible in the controls, reversible in one click, and drawn
over marked samples -- so what the data actually says is never hidden
by either. That is the condition that makes a non-conservative default
acceptable: it is a presentation the reader can see and undo, not a
claim they cannot check.

### 3.11.6 A knot sits at its sample's time, not its column's

Every knot was placed at its column's index, so up to a column from the
time of the sample it came from. The column edges move with every pan
and pinch step, so the curve through the knots moved under the same
instants, and the holder saw it on the Fold as rain shimmering while
pinching, after sec 3.18.4 had removed the larger fault. **Each knot now
records when it is**: the temperature knot at the mean of its samples'
starts, since it is their mean, and rain, chance and wind at the start
of the one sample whose value they carry. The curve and the sample
marks both place it there, clamped into its own column so rounding in
the column edges cannot carry it into a neighbour's. The readout
marker's dot goes with it.

`test_view`'s `the_curve_does_not_shimmer_as_the_view_moves` renders
hourly samples at 330 seconds a column, then the same view shifted by
one to five minutes, and compares the line's height under the same
instants. The worst difference is 0.41 px, against 2.19 px with knots
at the column index.

### 3.11.7 Following the default is a choice the file keeps

The interpolation, the rounding and the scale's steadiness (sec 3.14)
were stored as bare values the moment somebody touched a control, and
nothing could remove one. Akima was chosen over monotone by looking
(sec 3.11.5), and a later look may choose again; whoever had once
clicked through the drop-down would never get the new answer, and
neither would whoever had picked akima knowingly be told apart from
someone who had merely passed it. The holder's rule of 2026-11-06,
*a config file records choices, not values*, and a finding relayed
from claude-guidelines the same week named the gap.

**Each now has a Default of its own**, which is stored as the key's
absence: `Default (akima)` and `Default (30 min)` head the two
drop-downs, `Default (Steady)` heads the steadiness drop-down where a
slider would abort (sec 11.6), and the desktop slider has a Default
button beside it, enabled only while the value is chosen -- the reset
arrow Qt Designer's property editor puts beside a changed property,
followed because a slider has no position that means "whatever the
build says". Picking a value by name pins it, **even the default's own
value**: that person chose akima, and keeps it if the default moves.
The widget's picture and the window read the same three through
`bbq_settings`, so both follow or both pin.

**`--interp` and `--smooth` stopped writing the file.** They are "for a
shot" (`src/main.cpp`), but they set the drop-down, whose change signal
saved the pick, so a screenshot run left a pin behind. They now set the
box with its signals blocked. Found while reading for the first fault:
the same shape, a value written by a path that never asked anybody.

`test_window`'s `a_graph_setting_follows_the_default_until_somebody_chooses`
asserts what an untouched window writes, which must be nothing; that
the command line writes nothing; that akima picked by name survives a
new window as a pin; and that Default and the slider's button remove
the key. Removing the `remove()` in the setter, and the signal blocker
in `set_interpolation`, each turned it red.

Theme and layout already had `Auto`, which is this shape: the stored
word `auto` says "follow", where these three say it by absence.

### 3.12 The readout snaps to samples

Hovering the graph shows a readout: the time, the values, and which
band and provider produced them.

**It snaps to the nearest real sample and never reports the cursor's
position.** That is the whole design. The curve between samples is
drawn rather than measured (sec 3.11), so reporting the value under the
pointer would put an interpolated number in a box that looks like a
reading -- wrong while looking fine, which is the failure this document
keeps naming. Snapping means every number in the box was reported by a
provider.

Naming the band and provider is what sec 3.4 kept the series separate
for. A reading that cannot say where it came from is most of the way to
a merged array.

The time comes from the sample's own timestamp, not from the column's
position. Deriving it from pixels put 06:00 samples in the box as
05:59 -- small, and exactly the kind of number that looks measured
because everything beside it is.

### 3.12.1 The axis is in the location's clock

**Settled: times are labelled where the weather is, not where the
reader is.** The graph also names the clock it is using, in the corner
by the time axis, because a fix nobody can see has not fixed the thing
that was wrong -- which was a graph quietly showing somebody else's
hours.

The zone is a property of the location, so it lives on the series and
the composite picks one:

- **A pinned station gives its own IANA name.** `tz` arrives in every
  PWS row, measured in sec 2.6.7.1 and noted then as a bonus. This is
  where it earned its place.
- **Without one, the forecast bands give an offset.** Every
  `validTimeLocal` carries the location's UTC offset, which is right
  for the moment it describes.

**The named zone is preferred over the offset**, and the difference is
not pedantry: an offset is a snapshot of a clock, correct until the
location changes it. `Europe/Stockholm` stays right across a
daylight-saving change; `+02:00` is wrong from that Sunday onwards, and
wrong in a way that looks like nothing at all.

Where neither says, the viewer's own clock is used and the corner says
`local` -- an honest admission rather than a guess.

The fetch time in the status line stays in the viewer's clock
deliberately. It answers "how long ago did this machine ask", which is
a question about the reader rather than about the weather.

#### 3.12.1.1 Measure the label, do not guess its width

The tick labels were drawn centred in a box hardcoded to 48 pixels, so
any stamp wider than the box overflowed and was cut at BOTH ends:
`Wed 14:00` rendered as `Ved 14:0`.

**A third of the labels were always correct, which is why it survived.**
`Fri` fits in 48 pixels; `Wed`, `Thu` and `Sat` do not. The fault
therefore appeared to follow the day of the week rather than the
drawing code, and a screen with `Fri` in the middle of it looked fine.

It had been noticed once before and answered in the wrong place. The
comment that used to sit above this code recorded the identical glyph
loss -- `Wed 02:00` clipped to `Ned 02:00` -- and fixed it by dropping
any label within a guessed 24 pixels of a margin. **That treated the
two positions where it had been seen and left every clipped label in
the middle of the graph untouched**, because the margin was never the
cause; the box was. It also dropped labels that would have fitted.

The box is measured from the text now, and the margin test uses the
same measurement, so a label is omitted only when it would genuinely
reach past a margin. `QFontMetrics` was already included and already
used twice elsewhere in this file -- the measurement was available all
along and this one site simply assumed instead.

**The general form is worth keeping.** A defect that presents on some
inputs and not others invites a fix at the position where it was
noticed, and that fix will pass the test that found it. Ask what
separates the inputs that fail from the ones that pass -- here, the
pixel width of three glyphs -- before deciding where the fault is.

**A label's limit is not always the plot edge.** With a gutter the zone
name sits outside the plot and the edge is the true boundary; edge to
edge on a phone there is no gutter, so the zone name is drawn INSIDE
the plot on the same row as the tick labels. A tick that cleared
`plot.left()` therefore landed on top of it, printing `CEST` and
`11:00` over each other as `CEST |1:00`.

That survived the measurement fix above and was photographed on the
device afterwards, which is the useful part: **the two faults looked
identical and had nothing to do with each other.** One was a box too
narrow for its text, the other two labels entitled to the same space.
A fix that makes a symptom rarer is not evidence that its cause was
the one found.

The limit is measured from the zone string rather than from the
80-pixel box it is drawn in, so a short name like `CEST` costs one tick
label instead of three.

### 3.13 The graph was read end to end, and held

A thousand lines, the largest surface with no automated coverage, read
for the same faults the network paths turned out to have. **It held.**
No live defect. Recorded because "we looked and found nothing" is a
result, and an unwritten one gets re-looked-for.

What was checked and why each is safe: every divisor is guarded before
use -- `plot.width()` by the 20-pixel early return, `rain_high` by
starting at 1.0 and only growing, the temperature span by the
four-degree widening that runs before the padding. Column indices are
bounded by `plot.width()` on both the cursor search and the three draw
passes, and `columns` is filled with exactly that many entries. The
rain path's subpaths each open and close on the baseline, so the
implicit close a filled `QPainterPath` performs runs along the bottom
rather than across the data.

Three latent things, none of them reachable today, all worth knowing
before somebody makes them reachable:

- **~~`set_window()` has no callers.~~ Removed, sec 16.54.** It was
  superseded by `set_layout` for the default and `set_view` for the
  user's own window, and it was the only entry point that could set a
  zero span -- which would divide by zero in `seconds_per_pixel`. It
  was left alone here because "removing public API is not a decision
  to take while reviewing something else"; the sweep that removed it
  was reviewing exactly this, so the condition was met rather than
  waived.
- **~~The knot invariant depends on arithmetic nobody stated.~~ The
  arithmetic was stated and had already stopped holding, sec 16.55.**
  The reading was right and its margin was not: "safe by a factor of
  two" was measured at the default span on a desktop, and the same
  sum on the Fold's 320-pixel cover screen gives about 270 s against a
  300 s band -- a factor of 1.1. **And the sentence that ends it named
  the wrong hazard.** It expected a finer band or a wider span to end
  the safety quietly; what ended it was the zoom added in sec 16.28,
  which lets any reader make the span arbitrarily wide by hand.
- **~~The readout box flips left when it will not fit right.~~ Fixed,
  sec 16.54.** The symptom recorded here was right and the mechanism
  had gone stale: by the time it was fixed the box WAS clamped on both
  sides, and the fault was the ORDER -- left clamp then right, so the
  right one won and carried the box off the left edge. Same outcome,
  different cause, which is why the observation was worth recording
  separately from the explanation.

One thing was wrong and is fixed: the readout's text colour was written
into the painter as a literal while the box's background and border were
palette entries. This file's own opening note calls a constant beside
the palette "a third opinion nobody set", and that is exactly what it
was.

### 3.14 The temperature axis holds still

The scale is computed from what is visible, which is exact and, while
scrolling, unreadable. Dragging slides new extremes in and out, so the
axis moves continuously under the curve -- and **the eye cannot tell a
temperature rising from an axis falling.**

Measured across five views of the same twelve-hour window, each shifted
twenty minutes: the top of the scale went 19.14, 19.15, 19.48, 19.81,
20.15. Every pan, a different axis.

Two things fix it, and both are needed:

- **The range is rounded OUTWARD to a quantum**, so it changes in
  visible steps rather than continuously.
- **The previous range is held** while it still contains the data and
  has not become wastefully large. Without the second half of that
  condition, a scale stretched once by a hot afternoon would stay
  stretched all week.

The same five views with the setting at 60 give 10.20 to 20.40, five
times over.

**It is a slider, not a switch**, because the useful answer is not yes or
no: a wide graph wants a firm scale to read a trend against, a narrow one
wants the detail back, and where between those is a matter of what
somebody is looking for. Zero keeps the exact-following behaviour every
version before this had, because that is a legitimate thing to want
rather than a bug being preserved.

### 3.15 The day is a boundary, not another tick

The axis answered "what hour is this" and never "what day". Past a span
of about a day the three-hourly shading stops carrying it: **that
shading is a ruler for the eye, and a ruler has no boundaries in it.**
Placing a point in a day meant counting bands back to a label on the
bottom edge, which is arithmetic the graph exists to avoid.

A heavier line at local midnight, running through both panels and the
ribbon so that a day reads as one column all the way down, and the day
it opens named beside it.

**The differentiator is form, not strength**, and the first version got
that wrong. It was a 2px line at the strongest contrast on the plot,
argued from "a boundary must outrank the ruler it interrupts". True,
and the wrong axis to argue on: in a picture whose lines are otherwise
measurements, the most emphatic line reads as a measurement.

Measured on the dark scheme, luminance across one row:

    day divider    74      <- brightest thing on the plot
    temperature    71
    grill bands    64
    grid           54
    background     35

The divider outshone the data it was drawn behind. Reported from the
phone as needing "less contrast, to signify they are part of the
background", which is exactly what the numbers say.

So it is broad and solid where the grid is thin and dotted, and it sits
with the furniture rather than above the data -- 57 against the grid's
54, below the bands at 64 and the curve at 71. **A band is legible at a
contrast far below what a line needs**, which is what makes the trade
available at all: width buys back the visibility that lowering the
contrast costs.

What actually answers "which day is this" is the NAME, bold on its
plate. The band only has to say where the day starts.

**The midnights are stepped through `QDateTime::addDays`, not by adding
86400 seconds.** A day is 23 or 25 hours on the two changeover nights,
so a fixed stride walks the divider an hour off the boundary on the
first of them and then keeps it there for the rest of the year -- a
fault that would appear twice a year, in a build nobody changed, and
look like a rendering bug rather than an arithmetic one. It is the same
reason the axis itself is in the location's clock (sec 3.12.1): the
clock the reader is standing in has irregularities that arithmetic on
epoch seconds does not model.

The name is drawn after the data, on the translucent plate the edge
labels use, because a divider nothing names says only that something
changed here. It is bold, since it has to be findable at a glance among
the hour labels along the bottom, which are quiet on purpose.

The colour is per scheme rather than shared, for the reason the rest of
the furniture is (sec 10.4): the measured data colours stay put across
light and dark, and only the ground and the furniture move.

### 3.16 The rain scale is fixed, so light rain looks light

The rain trace was scaled to the largest rate in view, floored at 1.0
mm/h, and drawn to 45% of the temperature panel at full height. **That
made the height meaningless as a quantity.** Drizzle at 1 mm/h reached
the same place as a downpour would, because each was the worst thing on
its own screen -- and the only clue was a small `1.0 mm/h` label at the
edge, which nobody reads before forming an impression. Reported from
the phone as "what is the green thing and why is it high up", which is
the question a scale like that is guaranteed to produce.

Full scale is now a constant 10 mm/h. The number is the meteorological
classification rather than a taste: light rain is under 2.5 mm/h,
moderate runs to about 10, and heavy is past it. So the bottom quarter
of the trace is light rain, the middle is moderate, and a trace filling
the band is genuinely heavy -- and it means the same thing on every
screen, at every zoom, on every day.

**Rates above full scale clamp rather than rescale**, and the edge
label gains a `+`. Rescaling is what the old behaviour did and it is
exactly the fault being removed; dropping the excess silently would
break sec 3.5, which takes the MAXIMUM rain in a column precisely
because losing a downpour is the one thing this graph cannot afford.
A clipped trace says so instead.

Measured on a render with synthetic observations at three rates, since
the live forecast had no rain to draw:

    24 mm/h    clamped at full scale, label reads "10+ mm/h"
    2.5 mm/h   about a quarter of the band
    0.4 mm/h   a few percent -- visible, and plainly slight

The old behaviour would have drawn all three at the same height on
three different screenfuls.

### 3.17 The readout is a row, not a panel

The readout was six stacked lines in an opaque box pinned inside the
plot: time, temperature, rain, chance, wind, and the source. It blocked
the graph it was describing. On a desktop that is a nuisance; on a
phone the box is a large share of a small picture and there is no
second window to move it to. Reported as "the box that shows data
blocks the view pretty seriously".

**Height was the fault, not width**, so the fields join into a single
row along the top of the plot. Six lines becomes one.

Three things went with it, each because something else already says it:

- **The provider.** `nowcast / wunderground` was the longest line in
  the old box and therefore set its width, to say what the provenance
  ribbon underneath says in colour. The band name stays; the provider
  goes.
- **The second decimal on rain.** It never decided anything.
- **The weekday, on a narrow screen.** The graph names every day across
  the top now (sec 3.15), so a readout repeating it is the cheapest
  thing in the row to lose.

**The narrow spelling is not a fallback for an unusual case.** The
Fold's cover screen is 320 logical pixels and the roomy row does not
fit it at all, so treating narrow as the exception would have stripped
the row back to the time and the temperature on the device people
actually carry. Below 420 pixels the weekday goes and the separators
drop from three spaces to one -- five separators at three spaces is a
dozen characters of nothing, which on that screen is a whole field.

Measured, and only then dropped. The row is fitted against the plot
width, and if it still does not fit, fields are removed from the END,
which is why they are built in order of what a reader wants: the time
and the temperature survive to the last. Clipping instead would be the
fault of sec 3.12.1.1 all over again. As it turns out nothing has to be
dropped at either size:

    320 px    07:15 17.0 C 0.0 mm/h 1% 9 km/h nowcast
    1080 px   Fri 07:00   17.0 C   0.0 mm/h   1%   9 km/h   nowcast

### 3.18 A sharpening band refines a quantity; it does not own a column

The temperature line disappeared, occasionally, in stretches. Reported
from the phone twice before it was caught in a screenshot, and the
screenshot is what solved it: the readout at the cursor said

    04:45  0.0 mm/h  radar

-- a time, a rain rate, a band, and **no temperature**.

MET Norway's nowcast is a five-minute radar extrapolation, and asking
it directly settles what it carries:

    step  0  02:40Z: air_temperature, precipitation_rate, wind_speed, ...
    step  1  02:45Z: precipitation_rate
    step 22  04:30Z: precipitation_rate
    steps carrying air_temperature: 1 of 23

**One step in twenty-three has a temperature.** The radar band is the
finest thing on the graph, so it won every column inside its two-hour
window, and `reduce()` gave the winner the whole column. With no
temperature in twenty-two of its samples there were no temperature
knots, so no curve was fitted and the line was absent -- exactly where
the data to draw it had been fetched and was sitting in memory.

**The code contradicted this document**, which already said what the
band was for: radar and extended "sharpen bands that already have a
source rather than supplying one that would otherwise be blank". It was
not sharpening. It was taking over.

So ownership skips it. `bbq_composite::owner_at()` returns the finest
band that describes the weather, `at()` keeps its old meaning, and the
rain is then sharpened from radar afterwards -- which is the half that
makes the band worth fetching at all, five-minute precipitation being a
better answer than an hourly mean.

**This is not the blending sec 3.7 forbids.** That rule is about one
quantity averaged across sources. Here each quantity still has exactly
one source, and the column still reports one band's account of itself;
radar refines the single field it is expert in. Both the drawn value
and the knot are replaced together, or the trace and the readout would
disagree about the same column.

The skip is named rather than inferred from whether a sample happens to
carry a temperature. A data-driven test would hand radar the column for
the five minutes of its first step and take it back for the next two
hours -- ownership flickering with the clock, which is worse than
either answer consistently.

A column that only radar covers still falls back to it, since a missing
shower is not an improvement on a missing line.

#### 3.18.1 The same fault in the scorer, where it cost more

The graph was not the only consumer taking the finest band's word for
everything. `bbq_grill_score()` called `at()` directly, so for the next
two hours it scored a radar sample -- and its own rule says an absent
temperature is neutral rather than cold, which is right when nothing
knows the temperature and wrong when the hourly band knows it and was
merely outranked.

**A freezing dry evening therefore scored as though it were warm**, in
exactly the window somebody is deciding whether to light a fire. The
graph fault made the picture wrong; this one made the recommendation
wrong, which is the thing the program is for.

The composition lives in `bbq_composite::resolved_at()` now, so the
rule is stated once and every consumer asking "what is it like at this
instant" gets the same answer. That the graph and the scorer had
drifted apart is the argument for putting it there rather than fixing
the scorer in place.

Guarded by a test that was watched to fail: with the scorer reading the
winning band's raw sample again, `radar_does_not_hide_the_cold` reports
1 C scoring as though the temperature were unknown.

The tray and the verification note had drifted too, and were found by
asking the question rather than by anyone noticing:

- **The tray showed `--` and "No reading for now"** whenever the
  observed band's last measurement had just ended, because radar then
  won `now` and carries no temperature. Intermittent by construction --
  it depended on how long ago the station last reported.
- **The verification note looked up the record of the winning band**,
  so it described radar rather than the band the graph had drawn, and
  radar has no temperature record to describe.

`correction.cpp` asks the same question and is correct, which is worth
recording: it wants only to know that SOMETHING covers the instant and
reads no field off the winner. A consumer is at risk here when it takes
a VALUE from the reading, not when it takes coverage.

Both halves are tested now, and both tests were watched to fail --
`radar_still_sharpens_the_rain` covers the half that is easy to lose
while fixing the first, since keeping radar from owning a column is
only correct if its rain still arrives.

#### 3.18.2 Replaced means replaced: the rain that flickered on zoom

Seen on the Fold 2026-10-29: pinching, the first two hours' rain
flickered. The holder read it as two sources disagreeing at different
scales, and that is what it was. `reduce()` did not replace the
column's rain with radar's, as this section says; it took the WETTER of
the owner's and radar's. A column holding a fifteen-minute nowcast
start took the nowcast's rate and the columns beside it took radar's,
so wherever the two disagreed the trace had spikes at the nowcast's
starts. Those moved with every zoom step. It also drew rain where radar
said it had stopped, which `bbq_composite::resolved_at()` already
refused (`radar_still_sharpens_the_rain`): two readers of one value
answering differently.

Within radar's reach a column's rain and its rain knot now come from
radar alone, still the maximum over radar's own samples (sec 3.5).
`test_view`'s `radar_s_rain_is_the_rain_at_every_zoom` asks the readout
at three zooms of a 4 mm/h nowcast under 1 mm/h radar, and reads 4.0
before the fix.

#### 3.18.3 Radar refines a band it outranks, and not an observation

Seen on the Fold the same day, with 3.18.2 installed: the rain still
flickered slightly by the now marker. Radar's first steps begin minutes
before now, under the station's last observations, and radar replaced
whatever owned the column, observed included. The declared order puts
observed at 300 and radar at 250 (sec 3.3), so a measured rate was
being overruled by an extrapolation of it. In the graph it was worse: a
column whose rain radar had cleared, with no radar sample starting in
it, had no rain knot at all, so rain came and went as the columns
moved. `resolved_at()` had the same fault.

Radar now refines only a band it outranks, in both. `test_model`'s
`radar_does_not_overrule_an_observation` and `test_view`'s
`an_observation_keeps_its_rain_under_radar` both fail at b082b33, the
second with a readout naming no rain at all.

**That was not the fault the holder was seeing**, and it made the
flicker worse: a whole hump now flickered in and out by the now marker.
ISTOCK877 had reported nothing all day (HTTP 204), so there were no
observations near now. What met was radar, from 11:55Z to 13:50Z, under
hourly forecast bands.

#### 3.18.4 Which source speaks is a property of an instant, not a column

b082b33 replaced the owner's rain wherever radar touched any part of a
column. The column holding radar's last step can also hold the next
hourly start; radar then erased that hour's rain knot and put its own
dry one in its place. With the knot gone the curve bridged the whole
hour, so a wet hour after radar's reach vanished or appeared as the
zoom moved the column edges. Deciding at the column's middle, the
first repair tried, only moved which column lost the knot: the test
below failed under it exactly as before.

The unit was wrong. A column is a slice of the screen, and which source
speaks for the rain is a property of an instant: radar where it
covers, otherwise the owner. So an owner sample's rain counts in a
column unless radar covers all of its part of the column, and its knot
counts unless radar covers its start. Radar adds its own, and the column
takes the maximum over its instants (sec 3.5). Each instant has one
source, so no rate depends on which column a start falls in.

`test_view`'s `radar_s_last_step_does_not_erase_the_next_hour` builds
the Fold's shape: rain from 14:00 in an hourly band, dry radar ending
at :55. It sweeps the view a minute at a time across a twenty-minute
column and asks for the 14:00 hour's 4.0 mm/h at each; at f8fbbb9 the
first shift already reads 0.0.

**Seen on the Fold with 837dd6f, 2026-10-29:** the holder reports the
flicker on that first hump is minimal now. What is left is most likely
the column reduction itself: every knot sits at its column's index
rather than at its sample's own time, so a knot moves by up to a
column as the zoom changes, and the curve through it moves with it.
Placing knots at their true fractional position was done next, as sec
3.11.6. The device then looked worse, and the cause turned out to be
neither: sec 3.18.5.


#### 3.18.5 And which band owns an instant decides its knot

With 54f41ad installed the holder reported the flicker by now as bad
as ever. Measured rather than guessed this time, on the data the phone
was drawing: a throwaway harness outside the tree fetched ISTOCK877's
bands once through `bbq_wu_fetch_once`, saved them, and ran the graph's
own column pipeline (`reduce()` and `apply_curve()`, by including the
source) over a 192-frame pinch from 36 hours to 2 around now. For each
minute from an hour before now to three after, it summed how much each
quantity's column value went back and forth between frames.

**There was no rain anywhere in it.** The hump right after now was the
temperature and the rain chance, and it was the same at 837dd6f,
54f41ad and HEAD, so neither knot placement nor any radar rule made or
cured it. What the holder saw as better and worse was most likely the
weather data changing between installs.

The cause: at 13:00Z the Open-Meteo hourly band and the WU nowcast each
start a sample, 9.2 C and 0% against 10.0 C and 2%. The nowcast owns
that instant. But a column's knots came only from the band owning the
column's MIDDLE, so the column holding 13:00Z took Open-Meteo's values
when its middle fell just before the hour and the nowcast's when it
fell after. That flipped with every zoom step, and the curve after now
flipped with it. It is sec 3.18.4's mistake in ownership rather than in
radar: which source speaks is a property of an instant.

Knots are now chosen per instant: a sample starting in the column is a
knot when its band owns the instant it starts at, whatever owns the
middle. Radar's rain is added per step by the same test. On the saved
data the summed jitter fell from 518 to 155 (degrees C, summed over
frames and minutes) for temperature and from 1108 to 109 (percent) for
chance. What remains sits half an hour before now, where the half-hour
rounding meets columns that merge samples as the zoom widens, and was
not chased. `test_view`'s `the_band_owning_an_instant_gives_its_knot`
reproduces the 13:00Z shape and reads Open-Meteo's 9.2 C at 54f41ad.

**Tried and taken out: drawing each curve through its knot's exact
position.** The theory was that a knot between two column edges has its
top cut off by an amount that changes with the zoom. The harness showed
the cut does happen with the rounding off. But the rounding is on by
default and flattens the peak, and the test written for it could not
tell the versions apart from pixels, since a narrow spike's tip is
mostly antialiasing. A change that cannot be shown to matter was left
out rather than kept on theory.

**Seen on the Fold with 17237d8, 2026-10-29:** the holder reports the
flicker gone.

#### 3.18.6 The sweep, kept as a diagnostic

The harness that found sec 3.18.5 is in the program now, on the
holder's word, so the next flicker starts with a measurement:

    bbq-predictor --sweep [--station ID] [--save-bands FILE]
    bbq-predictor --sweep --load-bands FILE

It fetches once, or loads a saved fetch, and replays a pinch from 36
hours to two about the present, a third of the way across, two per
cent a frame. For each minute from an hour before to three after, it
follows each quantity's drawn value across the frames and scores what it
travelled beyond its net change; a steady rise scores nothing. It
prints the total per quantity and the five moments that moved most. It
builds no window, so it runs headless, and honours `--interp`,
`--smooth` and the width of `--size`.

Three parts, each for a reason:

- `bbq_graph_columns()` is the paint's own column pipeline, which the
  paint now calls through the same function, so the sweep cannot
  measure a graph other than the one drawn. Tests can ask it for values
  where four of today's pixel tests could not tell versions apart.
- The sweep reads the drawn line AT each moment, between the two column
  points either side, because that is what is drawn. Reading one
  column made every step in the data score its whole height, as the
  column began just before the step or just on it: the 13:00Z case
  scored 65 with the fix in, and 46 read this way.
- `--save-bands` and `--load-bands` keep a fetch as text, one sample a
  line with "-" for an absent field, so one fetch can be swept by two
  builds. That is what showed sec 3.18.5's fault to be the same in
  three builds, rather than the weather changing between installs.

`test_view` holds it: the band file round trip and its refusals, and
the sweep over sec 3.18.5's shape scoring 46 for temperature and 122 for
chance with the fix, against 569 and 1423 with the owner taken at the
column's middle. Run live on 2026-10-29 at 13:24Z it scored 12.7 for
temperature, and 408 for chance, the most at an hour before now. That
remainder is not investigated.

### 3.19 One plot, and rain is blue

The chart had two panels: temperature, wind and rain rate above, and
rain chance in a 46-pixel strip below with its own 0..100 scale. The
reasoning for the split still holds in half -- a percentage has nothing
to do with either axis above it, and hanging it off one would make a
scale mean two things -- but the strip cost more than it bought. It is
unreadable at that size on a phone, and it took a fifth of the height
from the series people actually look at. The rain RATE had a second
problem of its own: it was drawn to 45% of the plot height, so it was
neither full scale nor sharing one.

Every series spans the full height now, each on its own mapping, layered
rather than stacked. That is what WU's forecast chart does, and it is
the shape this chart already was -- an area with the temperature over
it.

**The rain colour changed from green to blue, and that is worth being
careful about**, because the colour it replaced was a MEASUREMENT: sec
3.8.2 records the data colours as sampled from WU's own chart, and
`#87c403` is their dashboard's precipitation series. A measurement is
not overridden lightly.

What settled it is that the measurement was of the wrong chart. The
dashboard plots observations in stacked panels; this plots a forecast
as layered areas, which is WU's FORECAST chart, and there rain is blue.
So the change supersedes the measurement rather than contradicting it --
both are WU, and this is the WU view this chart actually is.

It also failed the only test a colour has. Asked twice what the green
line was, the copyright holder's second answer was "I don't know what
the green one is". A colour whose meaning has to be looked up is not
doing the job a colour is for.

**The chance is painted FIRST now, and that is a defect this change
created and nearly shipped.** It was drawn last while it had a panel to
itself, where nothing could be hidden behind it. Full height in a shared
plot it covers the temperature line on any hour the chance is high --
which is exactly the hours somebody is reading the chart to decide
about.

A dry forecast cannot ask that question: with no rain the area lies flat
against the bottom and the line is untouched whatever the order. So the
test is certain rain -- 100% chance and 8 mm/h -- and it counts unmixed
temperature-red pixels in a rendered image, because a wash drawn over
the line BLENDS rather than covers and a blend is what a looser
assertion would let through. Sabotaged by restoring the old paint order:
3 unmixed red pixels against several thousand.

#### 3.19.1 The wind was on top of the line it is context for

The wind trace carries a comment saying it is drawn "under everything
else... context for the grilling score rather than a headline", and it
was painted after the temperature. So wherever the two crossed, a dotted
grey line put holes in the red one.

The same defect as the rain chance directly above it, from the same
cause: an order that was harmless while each series had somewhere else
to be, and stopped being harmless when they came to share a plot.
Finding the second one took asking what else in that function was
ordered on an assumption that had just changed -- not reading the code
again, which had already been read.

**The test asserts a relationship, because a count could not be made
sharp here.** Contriving a fixture where wind and temperature coincide
needs both scales solved at once and they are derived from the data. But
whether the wind is SHOWN cannot change the temperature line at all --
so the same render with wind on and off must give pixel-identical red,
and every crossing is a place where a wrong order breaks it. Against the
old order it reports one pixel lost, which is the true size of the
defect and exactly the kind of number a threshold would have waved
through.

It is drawn over the rain areas rather than beneath them, which is the
one place this is not literally under everything. A dotted line behind a
filled area is most of the way to not being drawn, and wind decides a
grilling window as often as temperature does.

#### 3.19.2 The caption sat on the line it was explaining

The corrected overlay is labelled where it starts, because an
unexplained second line on a weather graph is worse than no second line.
It was drawn 16 pixels above the head of that line, which is exactly
where the temperature trace is: a POSITIVE bias means the forecast runs
warm, so the correction is drawn BELOW it, and above the head is the red
line.

Which side is clear depends on the sign of the correction, so it is
taken from the temperature's own position at that column rather than
assumed, and the caption goes on the far side. Both branches were
rendered before this was believed -- seeding +2 C per bucket puts the
correction below and the caption below it, seeding -2 C puts both above
-- which is the whole reason `--seed-verification` can take a negative
number.

It is haloed as well, for the reason sec 4.3 gives for the tray: it is
drawn over a rain wash and a grill-window shading whose darkness is the
weather's to decide, not the layout's.

**Not covered by a test, and the reason is the honest one rather than an
omission.** The invariant is "not on top of the other line", which in
pixels means measuring the distance from a caption to a curve that moves
with the data; the fixture would encode the arithmetic it is checking.
Layout is the one part of this project the documented method is to LOOK
at, and both branches were looked at.

### 3.20 The furniture stopped competing with the data

Four changes, asked for by the copyright holder after using the chart on
a phone, and they are one idea: the plot should be plain, and everything
that is not data should say its piece at the edge.

**The alternating hour bands are gone.** They were measured from WU and
are the cheapest density cue there is -- and they tint half the plot, so
every curve is read against two grounds instead of one. With a rain wash
over the top (sec 3.19) that is three tints deep before any data is
drawn. On a dark theme it reads as noise.

**The full-height dotted rule at each labelled hour is gone too**, for
the same reason: it crossed every curve on the chart. What is left is a
short mark at the top edge and one at the bottom, seven pixels each, at
the hours that carry a label -- so a mark and the text naming it are the
same event.

**Now is yellow.** It was WU's blue, and on a chart whose rain became
blue in sec 3.19 that said "another band" rather than "here". Yellow is
the one hue nothing else on this chart uses.

**The day divider is a thin cut** rather than a six-pixel band. The band
was legible at low contrast because it was wide; a cut is legible
because it is sharp, and it takes no plot with it.

**Two of these needed a second attempt, and both for reasons worth
keeping.**

The hour marks were first drawn at the BAND step, which put ticks where
nothing was written -- the labels are on a different rhythm. Correcting
that overshot: marking only the labelled times is one mark every six
hours at a day's zoom, which is a scale rather than the hour breaks that
were asked for. Both are drawn now -- every hour short and at
under half weight, the labelled ones long and full strength, so they
read as minor and major rather than as a row of identical marks. Length
alone was not enough separation at real size: a row of full-strength
ticks reads as its own rule along the edge, which is close to the thing
the banding was removed for -- and the hourly ones are skipped entirely below about
seven pixels an hour, since a fortnight's zoom would otherwise carry 336
of them.

And they were drawn with that axis, which is under the series, so the
rain area buried the bottom half of every mark on exactly the days it
rains. They are collected during the axis pass and drawn after the data
now. Seven pixels of furniture at the extreme edge is the one thing on
this chart worth putting over the top, and it is the third time in this
project that paint order has been the defect rather than the drawing
(sec 3.19, sec 3.19.1).

**The light theme does not take the same two colours**, and that is
settled: put to the copyright holder as a judgement made against the
literal request, and confirmed by them 2026-09-03. It is recorded as
settled rather than as somebody's taste so that a later pass reading
"yellow and white" in this section does not take the light palette for
drift and correct it back. A yellow bright enough to read
against near-black is nearly invisible against white, and a white cut on
a white ground is nothing at all -- so the light palette uses amber and
a dark grey. The rule this follows is already the project's: furniture
follows the desktop, measured data colours do not (sec 3.8.4).

### 3.21 The label scaling never worked on the phone

`bbq_metrics` carries a `label_scale`, and the graph applied it as

    font.setPointSizeF(font.pointSizeF() * m_metrics.label_scale);

which is the obvious spelling and is wrong wherever a font is sized in
PIXELS. On Android the UI font is, so `pointSizeF()` returns -1, the
product is negative, and Qt refuses it:

    QFont::setPointSizeF: Point size <= 0 (-1.000000)

The font then keeps whatever size it already had. **So the scaling
silently did nothing on the one platform whose labels most needed it**,
at both sites -- the gutter font and the time-axis font -- and said so on
every paint, to a log nobody reads.

Found by reading logcat while chasing something else entirely: the
archive had stopped advancing, the app reported no fetch failure, and
this was sitting in the same output. A warning that repeats on every
frame is invisible for the same reason a constant hum is.

`scaled_font()` now scales by whichever unit the font actually declares,
and leaves a font that declares neither alone rather than guessing.

**The test counts the COMPLAINT rather than measuring a font.** What
went wrong is that Qt was asked for something impossible, so the refusal
is the evidence -- and a message handler counting it is a sharper probe
than reading a size back, which would pass on a desktop whatever the
code did. The fixture asserts up front that its font really does report
a negative point size, so it cannot quietly stop asking the question.
Sabotaged by restoring the points-only spelling.


**The README's opening was rewritten 2026-10-29** to the global rule that
a README opens with what the software is worth (claude-guidelines
e1b41e1, from its message 20261029T1321Z to this inbox, recorded here and
deleted with that tree's two tooling notices of 10:28 and 10:50Z, which
needed nothing here). It names the neighbours -- Weather Underground's
site, yr.no, meteoblue, the GNOME and KDE applets -- and lists what this
does that they do not, each a thing the program does today. The rule
was amended the same day (claude-guidelines a57a385): a README describes
the software as it is meant to be, from the aims here, and says once
what is not there yet. So the opening includes the server half of sec
15 as part of the design, and the old status section -- which had said
the Android build does not complete, true until sec 11.2 was cleared --
is a two-item "Not there yet": the applet's server key (sec 15) and the
phone's background fetch (sec 17). The second came out on 2026-11-02,
when sec 17.7 made the fetch work.

## 4. The tray

### 4.1 Which desktop, answered by running it

`QSystemTrayIcon` on Linux means StatusNotifierItem. KDE Plasma serves
it natively; a bare GNOME session does not, and there the tray half of
sec 0's brief is simply absent.

**This was open until the applet was run on the real display, where the
tray is available.** It stayed open through the whole tray design, and
being unable to answer it turned out not to block anything -- because
the honest response to "there might be no tray" is a fallback, and the
fallback is worth having whatever the answer is.

Two things came out of it that a decision on paper would not have
produced:

- **Quit follows the tray.** A tray applet should not exit when its
  window closes, but that holds only where there IS a tray; without
  one the window is the entire interface, and keeping the process alive
  after it closes leaves something running with no way to see, reach or
  quit it short of `kill`. The setting is decided from
  `is_available()` before the window is shown, so the two halves cannot
  disagree.
- **The fallback is exercised constantly.** The offscreen platform
  reports no tray, so every rendered shot in this project takes the
  no-tray path. It is the most-tested branch in the program rather than
  a courtesy nobody runs.

### 4.2 The tray shows the weather

**The icon is the current temperature**, and it turns red when the data
behind it has gone stale.

That is sec 2.4's other half finally being done rather than asked for.
The document has said since the first commit that a failed refresh must
be visible *in the tray icon as well as in the window*, and the icon
was a placeholder dot for thirty commits -- which made the systray half
of sec 0's brief a coloured circle.

**Stale is two hours**, which is two missed hourly refreshes. The
slowest band legitimately reaches an hour old between fetches (sec
2.5.1), so anything tighter would cry stale on a working applet.

The tooltip carries what a number cannot: which band the reading came
from, how old the oldest band is, and the grilling verdict. **Stale is
said in words there as well as in colour**, because a colour alone is a
claim only somebody who already knows the convention can read.

### 4.2.1 The icon is measured, not guessed

The digits are sized by measuring the text and shrinking until it fits,
rather than by a fraction of the icon height.

The first version set the pixel size to the icon's height, which is the
height of the em box and not of the digits, so "20" rendered a size too
large and lost its top and bottom to the edges. Found by rendering the
icon to a file and looking at it -- `--tray-icon` exists for that,
because a tray cannot be screenshotted from here and the icon is now
the applet's main surface.

### 4.3 The tray number is outlined, because the panel is not ours

The reading was drawn in near-black, which is right on the light panels
it was written against and all but invisible on a dark one. Measured by
compositing the icon onto the colours a panel actually is: on `#1c1c1c`
the digits disappear completely, and on `#2b2b2b` they are a smudge.

Qt offers no reliable way to ask what is behind a tray icon, and the
answer changes when somebody switches theme without the icon being
redrawn -- so choosing an ink to suit the background is guessing, twice.
A light halo under a dark fill needs no guess: the halo carries the
contrast on a dark panel and the fill carries it on a light one. It is
what map labels do, and for the same reason, since they are drawn over
terrain nobody controls.

Stroked first and filled over the top, so the digits keep the weight the
font gave them -- a stroke is centred on the outline, and filling
afterwards puts back the half that falls inside. Centred on the INK box
rather than the em box, because `drawText`'s AlignCenter centres the
line box, ascent and descent included, and a path placed the same way
sits visibly high.

**The allowance for the halo is half its width, not all of it, and that
was decided by looking.** The first version reserved the full width,
which shrank the font a size at 22 pixels and left the digits thin and
muddy -- worse than the problem in the case that matters most, since 22
is what most panels draw. Reserving the outward half keeps the glyph the
size it was and clips nothing visible.

**`--tray-icon` saved the 44-pixel pixmap alone**, so the size that
ships to a small panel had never been looked at, and a halo that reads
well at 44 can close up a digit's counters at 22. It writes both now.
A diagnostic that shows half of what the program produces invites a
conclusion about the other half.

### 4.4 In a terminal: the same window, and the graph twice

Asked for by the holder 2026-11-25, as "running in qtty", with a graphics
view and a text view. **qtty is not a terminal**, which the entry in sec
9.2 took it for: it is the library that puts an ordinary Qt window on a
terminal's character grid. So the applet did not need a second interface,
and has none. `bbq-predictor --tui` builds the same `bbq_main_window`,
and every control works through qtty as it is.

**The graph is the part that had to be thought about**, because qtty's
way with a custom-painted widget is to snap each stroke to a cell, which
this one does not survive. It has two ways of drawing, chosen by what the
terminal answers or by `--tui text` and `--tui pixels`:

- **As a picture**, where the terminal takes them: kitty's protocol,
  sixel or iTerm2's. It is the painted graph itself, through
  `paint_graph()`, which draws on any painter -- `QWidget::render()` from
  inside the widget's own paint left it with no paint device at all, and
  the picture came out blank.
- **In characters** (`bbq_text_graph`), anywhere else. A half-block mosaic
  of the picture, qtty's own fallback, has two pixels to a cell, and the
  labels alone need a dozen. The lines are braille, two dots by four to a
  cell; the rain is bars of eighth blocks; the grilling windows are a rule
  of their own under the plot, since a wash behind thin dots is what sec
  16.29 says a wash cannot be; the bands are the ribbon.

**Both go through `bbq_graph_columns()`**, the pipeline the painted graph
draws from, and the view, the wheel, the drag, the keys, the parked
readout, the axis that holds still and the accessible description are the
base class's. So the character graph is a last step and not a second
graph: `it_says_what_the_painted_graph_says` holds the two to one
sentence. It leaves out the corrected band's rain, and the sample marks,
which at two dots to a cell would be the line.

**Plus, minus and Home** zoom and come back, in the window too: they were
the wheel's and the double click's alone, and a terminal may have no
mouse.

**Seen** in tmux at 80 by 24 and up, in kitty 0.41 with dark and light
grounds, and in xterm as a VT340 for sixel, on live data from vibes.se.
In sixel's palette the rain chance is grey rather than blue. Not seen:
iTerm2. In the Linux console's sixteen colours it reads well too.

**qtty could draw the painted graph in cells itself, and is not left to.**
A `PixelSurface` painting `paint_graph()` would do away with
`bbq_text_graph`, and has been looked at beside it three times, on the
weather `tool/screenshot.py` makes up, in tmux. At ff2a180 (2026-12-11) the
chance of rain and the spread of the temperature were solid blocks over
the curves. At b72874b (2026-12-17), 120 by 36, where the terminal names no
ground: the rain and its chance are gone, the ribbon of bands is gone, and
labels are cut -- `9 C` for 29 C, `bias-co`, `EST`. What a cell can show is a
choice about the weather, the chance as an outline, the windows as a rule
under the plot, and those choices are in `bbq_text_graph`. Those three
were mended in 5b19d47, and at c2fcd16 (2026-12-21) nothing is cut and the
rain, the chance and the ribbon are all there. Ours stays all the same:
the rain is a body and not a second outline crossing the chance's, the
temperature is the brightest thing in the picture and not a dark red, and
the hours stand under the ribbon, where the painted one's print over it.

### 4.4.1 What the terminal's own ground decides

The graph's `auto` theme asks the terminal, before the desktop's files:
those answer for whichever machine the program runs on, and over ssh that
is another one. Dark is assumed until the terminal answers. A theme chosen
against the terminal brings its ground with it, controls and all, by
handing qtty the palette: filling alone did nothing, because qtty reads a
white fill as the light palette's Base and so as the terminal's own
ground.

The inks are lifted to 4.5:1 against the palette's ground. In 256 colours
the temperature's red became #af0000, at 2.4:1 on near-black, and a dot is
thinner than the two-pixel line the palette's floor of 3:1 was set for.

### 4.4.2 The picture is at the terminal's own resolution

The graph is drawn at the widget's size in cells times the cell the
terminal says it has, so a screen whose cell is twice qtty's grid's gets
twice the detail and nothing is resampled on the way.

**It was at the grid's size until 2026-12-11.** qtty took every picture
to be in its grid's pixels and scaled it to the terminal's cell, so one
made at the terminal's resolution was scaled twice: in kitty with a cell
of 9 by 18 against the grid's 10 by 19 it stopped a tenth short of its
cells, both ways. Reported to it, and since its 1b1fcfa it scales by the
rectangle a picture is drawn into, which here is the whole graph.

The cell comes from the terminal, and sizes an allocation, so one under
4 pixels or over six times the grid's is not believed and the grid's size
is used, as it is before the terminal has answered.

### 4.4.3 The README's pictures

`make screenshots` takes both, the window and the terminal, from the
current build (claude-guidelines' rule, inbox 20261126T2151Z). **The
weather in them is made up** by `tool/screenshot.py`, under faketime and
with settings of its own, so they name nobody's station and two runs give
the same bytes. The window got a way to show a saved fetch for it:
`--load-bands` with `--shot` or `--tui`, where it was the sweep's alone.

### 4.4.4 How it is built

qtty is a submodule, built into `$(BUILD_DIR)/qtty` by its own project
file, and only `src/tui/terminal.cpp` and its test know it. `TUI=no`
leaves it out, and `--tui` then says so. Android and the server never
have it. **It is on by default**, unlike raidcfgd's: the holder asked for
the program to run there, and a view a packaged build does not have is
one nobody runs. The
applet grew from 765,040 to 1,381,632 bytes for it, stripped, at -Os
(2026-12-10); `TUI=no` is there for whoever would rather not.

**It needs a monospace font on the machine it runs on**, which a server
reached over ssh may not have: qtty measures its grid from DejaVu Sans
Mono and aborts, saying so, where there is none. The package recommends
`fonts-dejavu-mono`, and the build and CI install it for the tests.

**The objects depend on the vendored headers, which took saying.** qmake
recorded `~/src/qtty`'s, beside this tree, while the compiler read the
submodule's, so moving the pin would have recompiled nothing. The last
lines of `bbq-predictor.pro` are raidcfgd's fix for it and `make
check-depends` its check, in `make check`: it failed on six headers
before and passes after. Our own rule asked too little beside it: qtkit's
files were none of its prerequisites, so its moved pin built nothing until
2026-12-21.

### 4.5 One applet to a desktop

Started twice, it was two icons in the panel, each fetching for itself.
qtkit's `qtkit_single_instance` holds a name for this user on this display,
and a later launch brings the first one's window up and ends.

**Only a launch with no options**, or `--in-tray` alone, takes part. One
that names a station, a view or a shot is a second window on purpose or a
diagnostic, and `--tui` is another place to look from. Nothing is lost by
two: the archive has its own locking (sec 12). So it is not a lock, and a
name that cannot be claimed is no reason not to start.

### 4.6 Started by the login {#login-start}

Status:  settled 2026-12-21
Decides: login-start

*Start at login* is in the tray's menu, off until chosen, and starts
`bbq-predictor --in-tray`: the icon and no window. The choice is the file
in `~/.config/autostart` and has no copy in our settings, since the
desktop's own dialog changes that file; the menu reads it as it opens.

**The panel may come after the program.** Which kind of tray it is for, Qt
settles as a `QSystemTrayIcon` is made, and one made before the panel's
D-Bus name existed never registered there, though `isSystemTrayAvailable()`
had turned true. So the tray is asked for each second and the icon made
again when it is there. After a minute without one the window opens, as
nothing else would lead to the program, and closing it quits (sec 4.1).
Seen 2026-12-21 under Xvfb with a bus of its own: a watcher 4 s late was
registered with, one there before was too, and with none the window came
after 60 s.

### 4.7 Told to stop

A logout, `kill` and Ctrl-C ended it where it stood. They quit through the
event loop now (`qtkit_on_stop_signals`), so the archive is closed; a second
one ends it as before. Not in a terminal, where qtty has the terminal to
put back.

## 5. Build

- `make` builds the app. It does not build tests.
- `make test` builds and runs the suite. It is built by that target and
  by nothing else, so a plain build stays fast -- which is paid for by
  never judging a test from a binary the target did not rebuild.
- `make check` is what must pass before committing.
- `make style` gates indentation and the document against the tree.
- `make hooks` installs the commit-msg hook from `tool/hooks/`.
- `BUILD_DIR` is the build output directory, and is settable.
- `-Os`, per the global rule. qmake's release default is `-O2` and is
  applied by the *generated* Makefile, so `bbq-predictor.pro` is the only
  place saying otherwise takes effect.

### 5.0 The binary is replaced, never written through

`make` copies beside the target and renames over it.

Writing directly fails with `ETXTBSY` the moment the previous build is
running -- the kernel refuses to modify a file it is executing -- so
`make` broke for exactly as long as the applet was open, which is a
poor trade for a GUI meant to be left running while it is worked on.

`rename(2)` replaces the directory entry rather than the file, so the
running process keeps its inode and carries on with the old code while
the next launch picks up the new binary. It is also atomic: the
previous recipe could leave a *truncated* executable at that path if
the copy were interrupted, replacing a working program with a broken
one.

The temporary sits in the same directory deliberately, because rename
cannot cross filesystems and `/tmp` frequently is one.

### 5.1 Proposed: packaging

**A proposal, not a decision.** `build-and-commit.md` says choosing a
packaging mechanism is a convention change to raise rather than make in
passing, so this is what raising it looks like. Nothing below is built.

### 5.1.1 The mechanism is not really in question

`dpkg-buildpackage` driving a `dh`-based `debian/rules`, which is what
the global guidance prefers and what **every sibling that packages
already does** -- measured by reading each tree rather than taken from
the document:

| | flags | `debian/rules` |
|---|---|---|
| hydra, situ, netcfgd, fuzzypickles, fmake, beerssh | `-b -us -uc` | `%:` then `dh $@` |
| apt-emerge | `--build=binary --no-sign` | same |
| raidcfgd | checks for the tool first | same |

Seven of eight spell the flags identically and the eighth asks for the
same thing in long form. There is no live disagreement to settle here.

The rules files are 4 to 12 lines of actual content, and two overrides
recur: `dh_auto_install` calling `make install DESTDIR=...`, and
`dh_auto_test` disabled because the suite wants a build tree the
packaging does not keep. **This project would need both**, and its
`install` target already honours `DESTDIR`.

### 5.1.2 What is actually unsettled

Three spellings differ, and all three belong to the group rather than
to this project:

- **Where artifacts land.** `$(BUILD_DIR)/deb` in hydra, situ and
  raidcfgd; `$(BUILD_DIR)` in fmake and beerssh; `dist/` in apt-emerge.
  `$(BUILD_DIR)/deb` reads best -- it keeps build output under one
  variable and says what the directory holds.
- **How they are collected** out of the parent directory
  `dpkg-buildpackage` writes to. raidcfgd's has learned the most: it
  moves `name_*` **and** `name-*`, having found that the first version
  left the `-dbgsym` package behind for ever.
- **Whether `dh` is now *the* convention** rather than what everybody
  happens to do. That is the question `build-and-commit.md` leaves for
  the holder, and eight trees agreeing is a good moment to answer it.

### 5.1.3 What this project would need

    debian/control        one binary package; dh_shlibdeps finds Qt
    debian/rules          %: dh $@, plus the two overrides above
    debian/changelog      gated against VERSION, as situ does
    debian/copyright      see below -- this is the blocker
    debian/source/format  3.0 (native)

**AppStream metainfo is on that list too, and carries the same
blocker.** Without `packaging/$(APP_ID).metainfo.xml` the applet is
invisible to every software centre, which beerssh supplies and this
project does not. It cannot be written yet: AppStream requires
`<project_license>`, so producing one means stating a licence, and that
is the decision sec 8 says is not mine.

Two smaller pieces of desktop integration, both done:

- **`StartupWMClass` is set**, measured with `xprop` on the running
  window rather than guessed. Without it the running window is not
  associated with its launcher and appears as a second, unnamed entry in
  the dock -- beerssh carries the same line and the same warning.
- **`QGuiApplication::setDesktopFileName("se.vibes.bbq-predictor")`
  is called** since 2026-11-24, when the program draws: the Wayland half
  of that same association. It had been left out as unverifiable without
  a build; the claude-guidelines session's measurement of this tree
  (inbox 20261124T2059Z) named it, and the build now carries it. The
  association itself is not seen on a Wayland session, there being none
  here.

**PNGs beside the SVG, since 2026-11-24, for TDE**, whose icon loader
takes a PNG before an SVG and draws an SVG with its own partial engine
(the `desktop-entry` rule, from TDE's source). `packaging/icon/` holds
16, 22, 32, 48, 64 and 128, rendered from the SVG with Inkscape and
committed, so a bare `make` needs no renderer; re-render them when the
SVG changes. The 16 and 22 were looked at enlarged: the red curve and
the blue rain both read. `make install` puts each at
`share/icons/hicolor/NxN/apps/se.vibes.bbq-predictor.png`, `uninstall`
removes those names, and the Debian package takes them through its
`usr/share/icons` line unchanged. A plain install (no `DESTDIR`) also
refreshes the desktop database, the icon cache and TDE's menu
(`tdebuildsycoca`) where those exist; a packager's leaves that to the
dpkg triggers. The entry's id stays `se.vibes.bbq-predictor`, the
reverse-DNS form the rule asks for.

Drafting this exposed one thing packaging would have shipped: the
desktop entry had named `Icon=se.vibes.bbq-predictor` since the first
commit and no icon existed. Fixed rather than left for the package to
carry -- `packaging/$(APP_ID).svg`, installed to
`share/icons/hicolor/scalable/apps` as beerssh does it.

### 5.1.4 The blocker is the licence, and it is not mine to move

`debian/copyright` carries a `License:` field. **This project has no
licence, deliberately (sec 8).**

The directive is explicit that a lint gate demanding a field is a
finding to report and not authority to decide, and that a blank field
must not be filled to quiet it. raidcfgd is the worked example and its
wording is the model: a `License: none-chosen` paragraph saying all
rights are reserved, that the absence is deliberate rather than an
oversight, and that **until a choice is made the package is not
distributable** -- the packaging exists so it can be built and
installed locally.

So packaging is possible now, and it produces something installable on
this machine and nowhere else. That may be exactly what is wanted; it
should be a decision rather than a discovery.

### 5.1.5 And a second thing to decide before distributing

Independent of the licence: a `.deb` is a distribution artifact, and
sec 2.2 records that the scraper violates Weather Underground's terms.

Building one locally changes nothing. Handing one to somebody else is a
different act from publishing source that carries a warning -- a
package installs and runs without anybody reading `project.md` sec 2
first. Worth settling alongside the licence rather than after.

### 5.1.6 Looking at it is the method

**Every layout defect in this project was found by rendering a picture
and looking at it.** Not one was found by reading the code, and none of
them would have failed a test that checked numbers:

- the temperature drawn as a staircase, which asserts that temperature
  is constant for an hour and then jumps (sec 3.8.1);
- the first fix for it doing nothing, because `range()` returns
  overlaps (sec 3.8.1);
- the radar band ending early when it replaced a longer one, seen in
  the provenance ribbon (sec 2.9.1);
- two bands sharing a colour in the strip whose only job is telling
  them apart (sec 2.10);
- the tray icon's digits clipped, because a font's pixel size is the em
  box and not the glyph (sec 4.2.1);
- the station field squeezed to `stati...` -- the one field the applet
  cannot work without (sec 2.6.6);
- a control reading "Off" over a visibly rounded curve, twice.

So the diagnostics exist to make looking cheap, and they are part of
the build rather than scratch work:

| Flag | What it renders |
|---|---|
| `--fetch-once` | every band through the feed, with holes and probes |
| `--shot FILE` | the window, headless |
| `--tray-icon FILE` | the tray icon, which cannot be screenshotted |
| `--cursor N` | parks the readout so a shot shows it |
| `--interp M` | a curve method, for comparing them side by side |
| `--smooth SECS` | a rounding radius, likewise |
| `--layout L` | the desktop or mobile shape, at a phone's proportions |

All of them answer before any widget is built or run under the
offscreen platform, so none needs a display.

### 5.1.7 The sanitizer build existed and had never been run

`make SANITIZE=1` was wired up early and nothing had ever executed what
it produced. The first run found two faults and a third on the way in,
which is a poor argument for building a gate and a good one for running
it.

**A live stack-use-after-scope, in the screenshot path.** The `--shot`
machinery kept a `bool taken` so the picture is grabbed once whether the
feed settles or the wall-clock timer fires first, and that bool was
declared inside the block that set the timers up. The lambdas reading it
run from timers during `app.exec()`, long after the block ended, so
every shot was deciding whether it had already been taken by reading a
dead stack slot. Undefined behaviour that worked: the slot generally
still held the right byte, which is why every picture this project
reasoned about came out correct. `main`'s own frame is alive for the
whole of `exec()`, so the fix is to declare it there.

**A leaked `QMenu`.** The tray's context menu is necessarily parentless
-- `QMenu` is a `QWidget` and `QSystemTrayIcon` is not, so there is no
parent to give it -- and `setContextMenu` does not take ownership. It
was never deleted. Nine and a half kilobytes across seventy-two
allocations, the menu and everything Qt hangs off one. A destructor owns
it now, and the sanitized build reports nothing at all.

**And `BUILD_DIR` did not isolate.** Found by being bitten rather than
by reading: `make BUILD_DIR=/tmp/bbq-asan SANITIZE=1` -- the README's own
example -- copied the sanitized binary over `./bbq-predictor`, where it
is slower, behaves differently, and looks identical. The whole reason
`build-and-commit.md` requires a settable build directory is so that an
isolated build cannot clobber a plain one, so the guarantee was exactly
backwards. The copy into the tree now happens only for the default
directory; anything else stays where it was built.

None of the three was reachable by reading alone, and all three sat
behind a target that had been present for weeks. **A gate nobody runs is
not a gate**, which is the same lesson as the four sessions of not
building, arriving from the other direction.

### 5.1.8 The hole scan could not report a hole at the end

`--fetch-once` walks the composite looking for uncovered stretches. Two
faults sat in its loop and cancelled each other out on ordinary data.

It scanned up to AND INCLUDING the end of coverage. A sample covers a
half-open span, so `at(end)` is never covered -- meaning every single
run opened a hole on its final step. And a hole still open when the scan
finished was dropped: not counted, not printed, not in the total.

Together those were invisible. The spurious final hole was silently
discarded by the same bug that would have discarded a real one. **A
genuinely uncovered tail would have been reported as `holes 0`** -- a
check answering the opposite of the truth, which is worse than one that
does not exist.

The scan stops before the exclusive end now, and an open hole is closed
against it. This is the same shape as the signature check in sec 11.2.1
and the reliability table in sec 12.11: a check that cannot report a
fault reads exactly like one finding nothing wrong.

### 5.2 The suite, and what it is for

**Not coverage.** Every test asserts a claim this document makes, on
the reasoning that a claim nothing checks is a claim that quietly stops
being true. `make check` is style plus tests, which is what the failing
`make test` existed to become.

Three binaries rather than one, so a failure names its subject in the
target that failed: interpolation, model, readers. None of them links
the widgets, so the suite needs no display.

The properties worth naming:

- **Monotone never overshoots**, checked densely across every span
  rather than at a few points, because an overshoot is a bulge between
  samples and sparse sampling is how you miss one.
- **Catmull-Rom DOES overshoot**, asserted deliberately. It is the
  reason monotone is the default, so if a change ever made it bounded,
  this test failing is the right way to find out.
- **Every method passes through its knots**, which is the line between
  interpolation and the rounding in sec 3.11.4.
- **Local linear smoothing reproduces a straight line exactly**,
  including at the ends -- the specific thing a weighted average gets
  wrong.
- **Rain outweighs warmth**, which is sec 7.2's multiply-don't-average
  in one assertion.
- **Rows arriving newest-first come back sorted**, which is sec 2.6.2's
  measured trap.

### 5.2.1 The suite was checked against being vacuous

Two deliberate sabotages, because a green suite proves nothing until it
has been seen to fail:

- Removing the `qpf` division failed
  `hourly_converts_accumulation_to_a_rate` and nothing else. The
  fixture uses a TWO-hour step precisely so a reader that forgot to
  divide cannot pass on one-hour data.
- Setting the observed band's priority below the forecast's failed
  `measured_beats_forecast` and nothing else. Both bands in that test
  step identically, so resolution cannot decide it -- only the declared
  table can.

The suite also refuses to run over zero binaries, and that guard fired
for real on its first run: the binaries built into `build-test/`
rather than the per-test subdirectories the glob expected, so a
correctly-built suite matched nothing. Without the check it would have
reported success over an empty list.

### 5.2.2 It found something on its first run

The provider tests are weighted entirely towards conversions, because
that is what a second provider is: the same quantities in somebody
else's units, spelling and clock. Every such mistake fails silently --
a wind out by 3.6, a rain rate out by 4, a series shifted by hours --
and none of them produces an error or an obviously wrong curve.

The first run failed. Open-Meteo's reader discarded a *wrong* timezone
name and accepted an *empty* one, because Qt returns the local zone for
an empty id and calls it valid. That is recorded in sec 2.10.1 and
fixed; the point here is that nothing else would have caught it. The
graph would have looked entirely normal, in the reader's own timezone,
which is the failure this project has now removed twice.

### 5.3 Unused code is collected at link time

The global size rule asks for `-ffunction-sections -fdata-sections` and
`-Wl,--gc-sections` beside `-Os` (claude-guidelines 36203af, relayed by
that tree's session 2026-11-05). They are in `gc_sections.pri`. Three
things include it, so the suite runs code collected the way the shipped
binaries are:
- `core.pri`, for the applet, the publisher and the Android library;
- `test/test_common.pri`, for the test binaries;
- `SERVE_CFLAGS`, for the daemon.

**Measured, 2026-11-05.** The "after" builds went into fresh directories,
because qmake's Makefiles do not rebuild objects when only flags change.
Text first, then the stripped file:

    applet        592,025 -> 556,625 text   615,160 -> 578,008 stripped  -6.0%
    publisher     437,189 -> 374,668 text   456,856 -> 390,968 stripped -14.4%
    serve daemon   18,161 ->  18,049 text
    Android .so   847,874 -> 844,102 text   868,872 -> 865,008 stripped  -0.4%

**Android gains little here, and why is not established.** The flag
reached the link (`-Wl,--gc-sections` on the `-shared` line), and Qt's
mkspec sets none of these itself. A shared library exports every symbol
not marked otherwise, 901 here, and an exported symbol is a root the
linker must keep -- which may explain the small figure, and was not
tested. hydra's `.so` lost 8.4% to the same flags the same day, more
than its desktop build did (claude-guidelines b68278a), so the export
argument does not predict a Qt app's figure. Testing it would mean
hiding symbols (`-fvisibility=hidden`), and its risk is exactly what
this rule warns about: Qt's loader finds `main()` by name. Not worth it
for at most a few per cent of an 865 kB library.

**Not because the NDK already collects.** claude-guidelines e6dd136
says Qt's Android mkspec and the NDK toolchain collect by default. On
this kit they do not. The baseline link line carried no
`--gc-sections`, and the compiles no `-ffunction-sections`. Qt keeps
both in `QMAKE_CFLAGS_SPLIT_SECTIONS` and `QMAKE_LFLAGS_GCSECTIONS`,
which apply only on request. NDK 27.2's clang, asked to compile a
two-function file for `aarch64-linux-android26`, put both in one
`.text`.

**Run against the collected binaries:** `make check` with fresh
`BUILD_DIR` and `TEST_BUILD_DIR`, 22 binaries, none failed. A collected
x86_64 APK on the API 33 emulator started, and its forced background
job fetched, wrote `widget.png` and ended ("main() returned 3", the
station silent).

**Nothing here is reached only by name or by section** in a way the
flags can break. The Java side declares no native methods. The C++ calls
into Java, not the reverse. `main()` stays exported.

### 5.4 A new version reaches the binary

**`make VERSION=9.9.9` went on printing 0.1.0**, measured 2026-11-13 in
an existing build directory. That was two faults in a row. The qmake
rule depended only on the `.pro`, so qmake did not rerun when the
values handed to it changed. And had it rerun, the version was a
`DEFINES`: an object depends on its source and headers, not on the
Makefile, so `main.o` would have kept the old string. A version bump
after a build would ship with the old `--version`. The
makefile-hazards rule on a dropped qmake define named the shape the
same day.

**Both halves are fixed.** `$(BUILD_DIR)/qmake.args` and the
publisher's copy hold what qmake was given. Each is rewritten only when
its text differs, and qmake's Makefile depends on it (raidcfgd's
`PATH_STAMP` is the shape). `core.pri` writes the version into
`bbq_version.h` in qmake's output directory, again only when the text
differs, and the two `main.cpp` include it. Header tracking then
recompiles exactly those two objects. The Android rule reruns qmake on
every build already, since `android-check` is phony, so it gets the
header without a stamp.

**Measured after it.** A second `make` wrote no file. `VERSION=9.9.9`
recompiled the two `main.o` and nothing else, and the applet and the
publisher both said 9.9.9. A plain `make` afterwards brought back
0.1.0. With the stamp dropped from the Makefile's prerequisites,
`VERSION=7.7.7` printed 0.1.0 again.

**And it broke the fmake build, which nothing here noticed for ten
days.** fmake's `defines` entry no longer reached the two mains once
they included `bbq_version.h`, which only qmake writes, so fmake stopped
at the missing include and built `serve` alone. Reported by the fmake
session (inbox 20261123T1835Z), with the remedy now in the tree: a
`[generate.version]` rule in `fmake.toml` runs `tool/version-header`,
which writes `gen/bbq_version.h` from `VERSION` only when its text
changes. qmake never sees `gen/`: its include path is its own output
directory and `src/`. Measured 2026-11-24 on a copy of the tracked tree
with fmake e15988a: exit 0, all three programs built, the applet and the
publisher both print 0.1.0, and a second fmake wrote no file. The
generator's own measurement of a `VERSION` change (only the two mains
recompiled) is the fmake session's, not repeated here.

### 5.5 A second `make deb` compiles nothing

**Every `make deb` rebuilt everything, and the package carried none of
Debian's hardening.** dpkg-buildpackage cleaned first, and dh's clean was
this Makefile's `distclean`. That removed `build/`, `build-test/`, the
Android trees and the built binaries. qmake writes a Makefile that reads
no CPPFLAGS, CXXFLAGS or LDFLAGS, so the applet and the publisher in
0.1.0-10 had 0 `_chk` imports. The workspace rule is the
debian-packaging skill's (inbox 20261125T1430Z).

What changed, all in the Makefile and `debian/rules`:

- `make deb` passes `-nc`. Before that it removes
  `debian/debhelper-build-stamp` and `debian/.debhelper`, and not with
  dh_clean, which deletes every `*.orig`, `*.rej` and `*~` in the tree.
- The package builds in `build-deb/` (`DEB_BUILD_DIR`), and its suite
  runs in `build-deb/test`. Every dh step gets the same environment,
  `BUILD_ENV` in `debian/rules`. A bare `dpkg-buildpackage` cleans with
  `make deb-clean`, which removes `build-deb/` and nothing else.
- The environment's flags reach qmake as `QMAKE_*FLAGS+=`, with `-O`
  filtered out, because `core.pri` owns `-Os`. A flags record in each
  qmake tree (`flags.source`) cleans that tree's objects when it changes.
  `QMAKE_CONFIG` is in the record too, so switching to `DEBUG=1` or
  `SANITIZE=1` in a tree built without them no longer links the old
  objects. A tree built before this cleans once.
- `bbq-predictor-serve` already took the flags on its compile line. It
  now has a record of them, `serve.flags`, so a change of flags relinks it.
- CFLAGS or CXXFLAGS on make's command line are refused. They would
  replace the whole line in the Makefile qmake writes.

Measured 2026-11-26 in a scratch clone:

- The sequence make, make deb, make deb, make, touch `src/main.cpp`,
  make deb, make compiled 84, 488, 0, 0, 1, 1 objects. The 488 includes
  the package's test tree. The suite passed (22 binaries) in each
  `make deb`, and a third make wrote no file.
- The applet and the publisher went from 0 `_chk` imports to 1 each,
  and the daemon has 5. All three have relro.
- `-dbgsym` holds one debug file per program, each named by its
  build-id and each with `.debug_info`.
- lintian is clean.
- A bare `dpkg-buildpackage` rebuilt `build-deb/` and wrote no file
  outside it and `debian/`. `build/` and the three binaries at the root
  survived its clean. The first version of `deb-clean` was placed above
  veryclean's last recipe line and took that `rm -f` of the binaries with
  it, and this check is what caught it.

**And it builds in parallel** (2026-12-24). dh hands `parallel=N` only to
the `dh_auto_*` steps it runs itself, and ours are overrides calling
`$(MAKE)`, so every package was built one file at a time. Nothing
showed it while the machine was idle; for 0.85, at a load of 156, the
build ran past an hour and was stopped. `make deb` passes `-J$(DEB_JOBS)`
(16), and `debian/rules` hands dpkg's `DEB_BUILD_OPTION_PARALLEL` to both
of its makes as `-j`.

## 6. Style

Three rules -- `snake_case`, tabs to indent and spaces to align,
lowercase filenames -- with the detail in `code-style.md` at the repo
root.

Qt's own API is called exactly as it is spelled (`setWindowTitle`,
`paintEvent`); names this project introduces stay `snake_case` with the
`bbq_` prefix where they reach the linker.

**A second gate fault deformed a test here, and the deformation is
still in the tree.** `style_gate.py` counts a braced INITIALISER as a
nesting level, so an aligned continuation inside `= {` is rejected while
the identical continuation inside `(` is accepted -- three fixtures
isolate it to the brace alone. `test/test_feed.cpp` builds a station
list as `QStringList queued; queued << ...` for no reason except to get
past that, and the braced list it replaced was correct.

It is signalled to `claude-guidelines` (commit `5c5a0de`), where the
session working on that lexer reproduced all three fixtures and judged
this the more tractable of its two open faults: it has an agreed-correct
answer, since the paren case already behaves as `code-style.md` says.

**That fix has since been attempted and failed**, producing 764 findings
across eleven trees -- for the reason the signal predicted, which is
that a change loosening the frame stack generally passes all three
fixtures and is worse than the fault. So do not wait on it: the
deformation below is here for a while.
**When the gate is fixed, revert that line to a braced list** -- it is
the visible half of the cost, and a deformation nobody reverts is how a
tool's error becomes the house style.

**One shape came up repeatedly and is not settled**: a statement
continued across lines without an open bracket -- an operator-led
`<<` chain, a wrapped signature inside an anonymous namespace, a
`.arg()` chain. The gate wants an extra indent level there, and
`code-style.md`'s worked example passes it verbatim, so the gate is not
disagreeing with the documented rule; the shape is simply not among the
settled exceptions. It has been restructured around six times rather
than settled once. The finding, and what was checked, is in this
project's `code-style.md`.

## 7. The grilling prediction

**Built.** The forecast is scored for grilling weather, the good
stretches are shaded on the graph, and the best one is named in words
above it.

### 7.1 The preferences are preferences

Everything else in this document was measured against a real response.
**None of sec 7 can be**, and the code keeps the numbers in one struct
rather than scattered through the arithmetic so the two are hard to
confuse. They are one cook's answers and another would set them
differently.

| Factor | Policy | Because |
|---|---|---|
| Temperature | zero at 5 C, full marks by 25 C, **no upper penalty** | warmer is always better; only cold counts against |
| Rain rate | graded to zero at 2 mm/h | drizzle is survivable, a downpour is not |
| Rain chance | tempers the score at half weight | the rate is the promise, the chance is the confidence around it |
| Wind | fine to 15 km/h, ruinous by 45 | it steals heat, blows smoke and carries embers |
| Hour | prime 16-21, usable 11-23, otherwise 0.15 | late afternoon into the evening is the point |
| Length | 2 h to be offered, 3 h to be preferred | both were asked for and they are not in conflict: one is a floor, the other a ranking |

### 7.2 The factors multiply

Not an average, and this is the one structural decision in the scoring.

**An averaging score recommends grilling in the rain because it is
warm.** Multiplying means a window has to be decent in every respect
rather than trading a downpour against a pleasant temperature, which is
how anybody actually decides whether to light a fire.

Three smaller consequences, each chosen rather than fallen into:

- **A missing field is neutral, not pessimistic.** No temperature
  reading is not the same as freezing, and scoring it as cold would
  bury good windows for want of a field.
- **The small hours score low, not zero.** Somebody grilling at two in
  the morning has reasons of their own; a zero would hide genuinely
  fine weather rather than merely rank it below the evening.
- **A gap ends a window rather than failing it.** A stretch nobody has
  a forecast for is not one to recommend, and not one to condemn
  either -- the same reasoning as sec 3.6.

### 7.3 Longer is better, but only up to a point

A six-hour window is not twice the afternoon a three-hour one is; it is
the same afternoon with more of it spare. So length raises the ranking
up to the preferred three hours and does nothing after, which stops a
long mediocre stretch outranking a short excellent one.

### 7.4 What it needed from the rest of the project

**Wind, which the model did not carry.** Added to the sample and read
from all four bands -- and it set the same trap the temperature did:
`windSpeed` in the forecasts and in the station's current reading,
`windspeedAvg` in the station's history. Three spellings of one
quantity in one API, failing the silent way, as a field that is simply
never populated.

**The location's clock**, so "evening" means evening where the fire is
(sec 3.12.1). Scoring the hour of the day would otherwise have been
scoring the reader's day rather than the weather's.

### 7.5 Absent rather than cheerful

Where nothing qualifies, the line says so. **"No grilling window in the
next three days" is a useful answer**, and inventing a mediocre one to
fill the space would be the same failure as a graph that draws through
missing data.

#### 7.5.1 And only as far as the forecast goes

Seen on a fresh install, 2026-12-10: with nothing fetched the line said
"No grilling window in the next three days" over "No forecast data yet".
No windows and no forecast gave the same empty list. The line now counts
from the last hour any band covers: three days where they are covered,
"in the next 7 h" where only the nowcast came, "No forecast yet" where
nothing did. With no place chosen it says to press Find, in place of an
error about a station and a geocode that nobody had been asked for.

### 7.6 Another cook can say so

Status:  settled 2026-12-11, by the holder: keep it

**Kept, on the holder's word of 2026-12-11.** Sec 16.131 had named this
a question for them -- the archive scores verdicts with the same policy,
so a cook's thresholds could change what archived scores mean -- and
the likely shape, display-only with the archive keeping the defaults. It
was built in that shape (c8594d7) before that entry was found, the
holder was asked, and kept it.

Sec 7.1's table was one cook's answers, and the README listed that as
not there yet. Since 2026-12-11 "Grilling...", beside "Grill windows",
asks eight of them: warm enough, too cold, the rain and the wind that
ruin it, the wind that does no harm, the first and last of the best
hours, and the shortest window worth offering. The rest -- how much the
chance counts, the usable hours, the score worth offering, the length
preferred -- is how the score works rather than what anybody likes, and
stays built in. A dialog rather than controls, since eight numbers
changed once a season would crowd the controls touched every day.

**Drop-downs, as every setting here is, and each is a choice or
nothing** (sec 3.11.7): the first entry is "Default (25 C)", the key
`grill/<name>` is absent while it is chosen, and only what changed is
written on OK. Spin boxes were built first and seen on an API 36 phone:
their arrows were a few millimetres for a finger, and stepping up from
"Default (25 C)" started at the bottom of the range, 0 C. A list offers
the steps a cook would tell apart -- a degree, half a millimetre of
rain, five km/h of wind, an hour -- and a value it does not offer,
written by hand, is shown and kept. Choices
are made one at a time, so the policy they make is put in order after
(`bbq_grill_policy_whole`): too cold gives way to warm enough, harmless
wind to ruinous, the best hours are put in order and the usable hours
widened round them, and the preferred length is never below the
shortest. The graph's shading, the verdict above it and the home-screen
widget's picture follow the choices.

**The archive's scoring does not** (sec 12.20): a forecast's grilling
score is kept to be compared over months, and scores taken under
different preferences would compare nothing. It stays on the built-in
policy, whose weather half is the part a forecast can get wrong.

## 8. Licence

**There is none, and that is not an oversight.** A licence is the
copyright holder's to choose and nobody else's, an absent one leaves
every option open, and no licence is better than a wrong one. Recorded
explicitly here so the absence does not read as a gap for a later pass to
close.

### 8.1 Published, by the holder's decision

This repository was local-only for most of its life, and that was a
decision rather than an oversight -- recorded here so a harmonizing
pass would not read the absence as drift and close it, since most of
the sibling projects carry a `github.com/funklord` remote.

**The copyright holder has since decided to publish it**, and that is
the one thing that moves it. The reasoning that kept it local is not
withdrawn so much as overruled by the person entitled to overrule it.

What that reasoning was, and why it still matters to know:

The tree contains a working scraper for Weather Underground's API key,
and sec 2.2 states in writing that using it violates their terms of
service. Keeping that on one machine and publishing it are different
acts. Publishing does not make sec 2.2 less true, and it is the reason
sec 2.2 is written as plainly as it is -- anybody arriving at this
repository meets that paragraph before they meet the code.

**Whether the repository is public or private is the holder's to set**,
and it is set on the hosting side rather than anywhere in this tree.
Nothing here depends on the answer; sec 2.2 is the same warning either
way.

### 8.1.1 No key has ever been in a commit

**Checked across the whole history before publishing, not just across
the working tree**: no 32-character hex string appears in any commit
this repository contains.

That is a property to keep rather than a fact to have established once.
A scraped key is somebody else's credential, git history is the one
place a mistake cannot be quietly deleted, and this repository now has
a remote -- so an accidental paste is published the moment it is
pushed.

The extraction pattern is documented in sec 2.6.1 and the key itself
is runtime state that is never written down (sec 2.3), which is what
makes the property easy to hold: there is nowhere in the tree a key is
supposed to live.

### 8.2 The holder is named, and that is not a licence

Instructed by the copyright holder 2026-08-29, across every private
project: the holder is named in the `--version` output, in the About
window where there is one, and in the README. Here that is two surfaces
-- this program has no About window -- and the line is the spelling two
sibling projects already carried, so it standardises rather than
invents:

    Copyright (C) 2026 Nabeel Sowan <nabeel@vibes.se>

The year is this project's own: the first commit is 2026-08-07.

**This is attribution and changes nothing above.** Authorship vests
automatically, so naming the holder states a fact and grants nobody
anything; sec 8's absence of a licence is untouched and stays
deliberate. The README's two sections are kept apart for that reason,
and the licence paragraph was not edited while adding the other.

**Explicitly not a per-file banner**, which the instruction ruled out.
Three surfaces because those are where a person actually looks -- what
the program says about itself, what its About box says, and what its
documentation says -- and a sweep that put a header on 67 source files
would be a different and unwanted change.

`code-style.md` deliberately gets nothing. It is a verbatim copy of the
global source, and a line added here would be drift from it rather than
attribution.

## 9. What has been decided, and what has not

### 9.1 Settled

**The data.**

- The key is scraped, with its consequences as requirements (sec 2)
- Multi-provider from the start, WU first; the internal series is ours
  and every provider translates into it, including WU (sec 2.7)
- Resolution is what qualifies a provider, not convenience (sec 2.8)
- The WU endpoints for every band, observed rather than documented
  (sec 2.6), and the key taken from an embedded request URL rather than
  the config blob (sec 2.6.1)
- MET Norway serves the radar band and Open-Meteo the extended one,
  each as a band of its own rather than a replacement, and each silent
  where it does not reach (sec 2.9, sec 2.10)
- The station is user-chosen and pinned; the geocode derives from it
  and is cached; an override wins and is shown (sec 2.6.5 to 2.6.7)
- Config is QSettings INI under `AppConfigLocation`, and the command
  line overrides the run rather than the configuration (sec 2.6.6,
  sec 2.6.8)
- Refresh is per band, on the clock, backing off on attempts rather
  than successes (sec 2.5.1)

**The model.**

- A sample is a span, not a point; canonical units C, mm/h, km/h,
  epoch UTC (sec 3.1)
- Rain is stored as a rate, so one axis works; rain chance is a third
  quantity and not a flavour of it (sec 3.2, sec 3.10)
- Precedence is declared, and measured beats forecast (sec 3.3)
- The composite is a view over the series, never a merge, because
  provenance is required (sec 3.4)
- Never upsample; downsample rain and chance by maximum (sec 3.5)
- Gaps are drawn as breaks, never interpolated across, at a threshold
  since checked against six bands rather than guessed (sec 3.6)
- Joins disappear through normalisation, never blending; a surviving
  step is information (sec 3.7)
- A current band anchors the present, capped and ranked below the
  forecasts so the extension can only fill a hole (sec 3.9)

**The graph.**

- QPainter over QtCharts, confirmed by building it (sec 3.8)
- The palette measured from WU's own dashboard, at the cost of
  following the desktop into dark mode (sec 3.8.2, sec 3.8.3)
- Seven interpolation methods chosen live, with the samples markable
  and monotone the default because it cannot overshoot (sec 3.11)
- Rounding is approximation and says so: the marks stay on the data
  while the curve leaves it (sec 3.11.4)
- Akima and thirty minutes as defaults, which are not the most
  conservative choices and are visible and reversible (sec 3.11.5)
- The readout snaps to real samples; times are in the location's clock
  and the graph names which clock (sec 3.12)

**The applet.**

- The tray shows the temperature and reddens when stale; quit follows
  tray availability (sec 4.1, sec 4.2)
- Desktop and mobile are two shapes rather than one that scales; the
  device supplies the default and the configuration overrules it, and
  the layout never resizes its own window (sec 10)
- The Android build runs on the shared vocabulary in `tool/android.mk`,
  spread from `~/.claude/tool/` like `style_gate.py` (sec 11)
- Grilling windows scored and shaded, preferences gathered in one place
  and marked as preferences (sec 7)

**The build.**

- The binary is replaced by rename, never written through (sec 5.0)
- Tests are built by `make test` and by nothing else; `make check` is
  style plus tests (sec 5.2)
- Looking at a rendered picture is the method, and the diagnostics
  exist to make it cheap (sec 5.1.1)
- No licence, deliberately and still (sec 8)
- Published by the holder's decision, having been deliberately local
  before it (sec 8.1)

### 9.2 Open

Each of these needs a decision rather than a drift. None of them blocks
anything.

- ~~**A dark-desktop variant**, given the measured palette is fixed and
  light.~~ Built five days after it was asked: light, dark and the
  device's answer since e8253ed (sec 10.4), and the applet follows a
  dark desktop, measured on this machine (sec 3.8.4)
- **Packaging**, built rather than proposed since sec 15.11: two
  packages from `dpkg-buildpackage` with `dh`, installed, and booted on
  Devuan under sysvinit and under OpenRC (sec 15.12.5). Where the artifacts
  land is `DEB_DIR`, settled across the siblings. What remains is two
  things that are the holder's alone: that `debian/copyright` needs a
  `License:` field this project deliberately cannot supply, and that a
  `.deb` is a distribution artifact where the source is not
- ~~**Finishing the Android build.**~~ Done. android-36 is installed,
  `ANDROID_TARGET_API` is 36, and the APK builds, installs and runs on
  the Note 9. The `compileSdk 35` floor sec 11.2 describes was real and
  is cleared; the entry is struck rather than deleted because the floor
  is Qt's and will move again
- **The steadiness slider on Android: back from API 33 up since
  44ff211** (2026-09-03), so the Fold (API 35) has it, and on every
  phone since 2026-12-24, the Note 9 (API 29) included, under qtkit's
  guard (sec 10.7.1). On the
  Fold, 2026-10-29, the app started and ran with TalkBack on and the
  slider in its controls, and did not abort. That is weaker than it
  sounds: `uiautomator` saw only three of the app's nodes, under
  TalkBack too, so whether Qt built the slider's node then is not
  shown. The accessibility factory that makes a slider and a scroll bar
  safe on API 29, qtkit's since 2026-12-24, is tested on a hull API 29 phone since 2026-12-23,
  watched to fail without it (sec 10.7.1); only Samsung's own framework
  is left to the Note 9
- ~~**The fetching server of sec 15**~~, proposed 2026-08-31 as a
  design. Built: the publisher, the daemon and the client's server
  path are secs 15.12 to 15.16. The publisher's public key is built in
  since 2026-11-24 (sec 15.12.7)
- ~~**Whether to implement the portal tier of the dark-desktop
  rule**~~, which waited on a `Qt6::DBus` dependency. Implemented
  2026-12-10, since the terminal view has it anyway (sec 3.8.4)
- ~~**Whether the Pin control should offer a per-station pin**
  (sec 12.18.1).~~ It does, since sec 12.18.2: "Pin others..." opens a
  checkable list of the known stations
- ~~**CI, which is free for this repository and unused.**~~ Running
  since sec 16.69: `.github/workflows/ci.yml` runs the gates and the
  offline suite on every push, and its first run found a defect (sec
  16.70). The Android build is not in it, for want of an SDK there
- ~~**How strong the rain wash should be.**~~ Settled at alpha 60 by the
  copyright holder, 2026-09-03. It was 90, chosen against a
  certain-downpour fixture -- the right method for the extreme, and
  silent about an ordinary day. What changed the answer is sec 3.20:
  with the hour bands gone the wash became the only tint left on the
  plot and carried more weight than it had as one of three
- ~~**Whether the three projects that shipped for Android first adopt
  `tool/android.mk`.**~~ They did: hydra, beerssh and fuzzypickles all
  carry it, re-checked 2026-10-25
- ~~**Whether to take Open-Meteo's quarter-hourly block where it is
  genuine.**~~ Taken since sec 2.10.5, as the regional band, where a
  native quarter-hourly model reaches the point
- ~~**qtty support**~~, built 2026-12-10 as sec 4.4: `--tui`, with the
  graph as a picture and as characters. What was asked, with one thing
  wrong in it -- qtty is a library that puts a Qt window in a terminal,
  not a terminal. The entry as it stood: (wanted by the holder,
  2026-11-25) bbq-predictor
  should run in qtty, the workspace's own terminal, so that qtty can be
  tested on harder graphical work than text -- a high-resolution
  temperature and rain graph that redraws, pans and pinches is exactly
  that. Not designed yet. **Both modes, settled by the holder the same
  day**: qtty is meant to support every kind of terminal, so
  bbq-predictor needs a graphics view, the graph drawn through the
  graphics protocols qtty speaks, and a text view for terminals with
  none, and both are tested anyway. Read qtty's `project.md` for what
  it renders and which protocols before designing either, and report
  what it handles badly to qtty's inbox rather than working around it
  here

### 9.3 Raised elsewhere

- **Statement continuations without an open bracket** have been
  restructured around six times rather than settled once. The gate is
  not disagreeing with the documented rule -- that was checked -- but
  the shape is not among the settled exceptions. It belongs to the
  global `code-style.md` rather than to this project, and the finding
  is recorded in this project's copy (sec 6)

## 10. Desktop and mobile are two shapes

**Not one layout that scales.** A phone has no pointer to hover, no
tray to sit in, a screen that is tall rather than wide, and a finger
instead of a cursor -- so the controls, the time window and the readout
each want a different answer rather than a bigger one.

The numbers live in one struct (`bbq_metrics`) so the two shapes can be
compared by reading it instead of hunting through paint code. Every
mobile value has a reason that is not "bigger":

| | Desktop | Mobile | Why |
|---|---|---|---|
| Time window | -3 h to +21 h | -2 h to +10 h | the same span on a narrower screen is the same data drawn thinner, and resolution is this graph's whole claim |
| Tick step | 3 h | 6 h | three-hourly labels collide at that width, and a collided label is worse than a missing one |
| Controls | one row | two columns | ten things in a row on a phone are two millimetres wide each |
| Marks and line | 2.0 / 2.0 | 3.0 / 2.6 | a phone is held further from the eye than a monitor sits from it |

### 10.1 The device decides, the configuration overrules

The default is compiled in: a build for Android is a build for a phone.
Asking the screen at runtime guesses wrong on exactly the machines
people notice -- a desktop with a touchscreen, a tablet in a keyboard
case, a phone plugged into a monitor.

So the setting is `auto`, `desktop` or `mobile`, and **a preference
somebody set is better evidence than a pixel count**.

### 10.2 The layout does not resize its own window

On a device the window is whatever the system gives it, so a layout
that resized itself would be arguing with the window manager about
something it does not own. The shape has to work at the size it is
handed -- which is also the only way to know it works.

Previewing the mobile shape on a desktop is a separate concern and
belongs to whatever is previewing, which is why `--layout` sizes the
window in the shot path rather than in the layout.

### 10.3 Three things a look found, that reading did not

- **The mobile shape was a font size.** `stack_controls` was set and
  only the spacing changed, so the controls stayed in one row and the
  "mobile" window came out *wider* than the desktop one. A flag that
  nothing acts on is worse than no flag.
- **A sentence was setting the width of a graph.** The verdict label's
  size hint is its text on one line, which held a phone-shaped window
  open to 1249 pixels. Wrapping was not enough; the horizontal hint had
  to be ignored outright.
- **The units label lost its units.** A right gutter chosen to look
  narrow clipped "1.0 mm/h" to "1.0 mm", then to "1.0 mm/l" at the
  second guess. It is measured from the widest string it has to hold
  now, the same way the tray icon's digits are (sec 4.2.1).

### 10.4 Light, dark, or the device's answer

**This reverses sec 3.8.3**, which fixed the graph's palette to Weather
Underground's measured colours on a white plot and refused to follow the
desktop into dark mode. That reasoning is still recorded and was right
for what it was deciding: a white plot with pale hour bands IS the look
sec 0 asked for, and following a desktop theme would have traded a
measured aesthetic for a system preference.

What changed is where the applet runs. **A white rectangle at night on a
phone is not a style choice, it is a torch.**

The data colours are identical in both schemes. They are measurements of
somebody else's chart (sec 3.8.2), and a measurement does not change
because the room got darker -- the temperature red is WU's red either
way. What changes is the ground it is drawn on and the furniture around
it: background, grid, band shading, axis text. Two entries are lifted in
dark rather than the palette being reworked, because WU's darker greens
and blues were chosen against white and go muddy on black.

Three things were decided while building it:

- **`auto` UNSETS the override rather than pinning the current answer.**
  Setting today's scheme would freeze it, so a phone switching to dark
  at sunset would stop being followed and the setting called "auto"
  would be the one that no longer was.
- **The palette is set explicitly, not left to the style.** Asking Qt to
  change colour scheme moved the graph and left the controls light -- a
  dark plot in a light window, which is worse than either and was the
  first thing a rendering showed. Whether a style honours the hint is
  the style's business; what the applet looks like is not.

  **The hint is advisory, and measurably so.** A test asserting on it
  found that `colorScheme()` reports Unknown immediately after
  `setColorScheme(Dark)` on the offscreen platform -- the request is
  simply ignored. So the theme is carried entirely by the palette, and
  the test asserts on that: light and dark must differ, and dark must be
  the darker of the two. Asserting on the hint would have passed where a
  platform honours it and failed where one does not, while saying
  nothing about what anybody sees on either.
- **The whole window follows, not only the graph.** The controls are
  what the eye lands on first on a phone.

### 10.4.1 And it did not follow anything until 2026-12-10

Found by walking this section against the code. "A phone switching to
dark at sunset" was the reason `auto` unsets the override, and nothing
listened for the switch: the device was asked once, at the start, and the
palette stated from that answer stayed. Android does not restart the app
for it either, since the manifest takes `uiMode` as its own to handle. So
an app left open was the torch this section was written against.

`follow_scheme()` asks again when Qt announces a change and when the
program comes back to the front, the second for a desktop that only
writes its colours to a file. It changes nothing where a theme was chosen
or the answer is the one on screen.

Measured on an API 34 phone with the app in front, as the plot's and the
controls' own pixels: night mode turned on left #ffffff and #f2f2f2 as
they were before the change, and gives #16181a and #1c1e20 after it,
and the light ones again when it is turned off.

### 10.5 On mobile there is no frame at all, and the numbers sit on the plot

A gutter is a frame by another name. The left margin and the measured
right one together take about a tenth of a phone screen to hold four
short labels, and that tenth is plot -- the difference between reading
an evening and squinting at it.

So on mobile the graph has **no horizontal margins anywhere**: not in
the window layout, and not inside the graph either. The axis numbers --
the temperature high and low, `100%`, the rain scale, the wind scale and
the zone -- are drawn ON TOP of the plot, each on a translucent plate in
the plot's own background colour. They do not need room; they need
contrast, which is a different problem with a much cheaper answer.

Both shapes draw their edge labels through one helper, so the desktop's
gutter and mobile's overlay cannot drift apart. The vertical margins
stay: the verdict above and the controls below need separating from the
plot, and Qt keeps the window's contents off the system's bars (sec 11.3),
because system furniture is not decoration and cannot be traded for width.

**One bug here is worth keeping.** The edge-to-edge rule was written
inside the `QT_VERSION >= 6.9` guard that the safe-area query needs. The
desktop build is 6.8, so the whole block compiled away and the mobile
shape silently kept its margins on the one platform where they could be
looked at. The shape must not depend on the Qt version; only the safe
area does.

### 10.6 Three defects a narrow screen found, and the flag that found them

The Fold's cover screen clipped the controls: the station field ran past
the right edge and the gutter labels were cut mid-character, `rain %`
reading as `ra`. Neither showed on the other phone, which is wider.

`--size` renders at a given size, so the defect became reproducible on
the desktop in one command instead of a build-install-look cycle per
attempt. **A defect found on one device stays device-specific until it
can be provoked somewhere it can be iterated on**, and guessing a width
to test at is how that happens.

Two separate faults came out of it.

**The mobile grid paired controls by POSITION.** It walked the control
list two at a time, which works exactly as long as every control has a
label -- and the checkboxes do not. From the first checkbox onward every
label sat beside somebody else's control: "Layout:" next to "Wind", its
combo on the following row beside "Theme:". A label that names the wrong
thing is worse than no label, and this was live on both phones rather
than being a narrow-screen problem at all. It is paired by meaning now:
a label takes the control that follows it, and unlabelled controls share
a row with each other.

**Nothing allowed the fields to shrink.** The station box's 150-pixel
minimum was chosen for a desktop row and had become a lower bound on the
whole window, so a narrow screen pushed the controls wider than the
display and clipped whatever was on the right. The value column takes
the slack now and the floor is low enough for a phone.

#### 10.6.1 The same fault again, in the widget nobody looked at

The cover screen clipped again, months later and in the same way: every
control on the right lost its border and the rain label `10 mm/h` was
cut to `10`. The cause was `bbq_forecast_graph`'s own
`setMinimumSize(360, 180)` -- **the identical mechanism as the station
box above**, in a different widget, left behind when that one was
fixed.

The arithmetic is worth stating because it is not visible from the
screenshot. The cover display is 840x2289 PHYSICAL pixels at 420dpi,
which is 320 LOGICAL pixels wide. A 360-wide floor overhangs that by
40, about a ninth of the screen. Nothing in the layout was wrong; there
was no room for it to be right in.

It also defeated the first attempt to reproduce it. Rendering at
`--size 840x2289` fits comfortably, because on the desktop those are
logical pixels and it is 2.6 times the room the phone has. **The size
to reproduce at is the logical one**, and the way to notice the
mistake is that the render came back 360 wide when 320 was asked for --
the floor announcing itself.

The lesson is the one in sec 3.12.1.1, arriving from a different
direction: the earlier fix addressed the widget where the symptom was
seen rather than the class of fault, so the same defect waited in the
next widget with a minimum in it. When a fix is "this floor was too
high", the question to ask before closing it is which other floors
there are.

### 10.7 A slider crashes the program on Android

Tapping anything in the window killed the process:

    JNI DETECTED ERROR IN APPLICATION: JNI CallVoidMethodV called with
    pending exception java.lang.NoSuchMethodError: no non-static method
    "...AccessibilityNodeInfo$RangeInfo;.<init>(IFFF)V"
    Fatal signal 6 (SIGABRT)

**It is Qt's bug, and it needs three things at once**, which is why
months of device checks never saw it. Qt's accessibility bridge builds
a `RangeInfo` for any widget that exposes a value, using a constructor
that exists only from **API 33**; the device is Android 10, **API 29**.
Qt guards the result with `if (rangeInfo.isValid())` but never clears
the JNI exception the failed construction leaves pending, so the next
JNI call aborts. It happens only while an accessibility service is
running -- here `com.jamworks.bxactions`, a Bixby-button remapper --
and only for a widget with a value range. Ours is the "Steady scale"
slider of sec 3.14.

Qt version-gates other calls in the same function
(`androidSdkVersion() >= 36`), just not this one.

Untouched, the program runs perfectly, which is exactly why every
earlier device check passed: nothing had ever tapped the screen.

**On Android the control was a drop-down instead**, below API 33 until
2026-12-24, when qtkit's guard (below) made the slider safe there and
said its value in words; the slider is on every phone since. A combo box carries
no value range, so the node is never built and the fault cannot occur.
The setting is the same number either way -- Off, Slight, Steady, Firm
against 0, 25, 60, 100 -- and the desktop keeps the slider, because the
argument in sec 3.14 for a continuous control still holds where it
does not crash. A stored value from a desktop is matched to the NEAREST
choice rather than reset, since a phone that silently zeroed it would
be worse than one that rounds.

**A drop-down was the first answer and it was too narrow.** Removing
the slider removed one widget with a range; the station list's popup
has a SCROLLBAR, which has a range too, and selecting from it aborted
the program exactly as the slider had. Qt creates scrollbars itself
inside every scrollable view, so no arrangement of the interface
avoids them -- which is what makes per-widget avoidance the wrong
shape of fix.

**What is narrow enough is withholding the VALUE.** Qt sets
`info.hasValue` if and only if the accessible interface offers a value
interface, so an accessibility factory that hands sliders, scrollbars,
dials and progress bars a plain `QAccessibleWidget` -- which has none
-- means the node is never built. Names, roles, focus and text still
reach Android; only the number is withheld, and only where it cannot
be delivered. Everything else is declined, so Qt's own factory answers
for it and accessibility is otherwise untouched.

**Since 2026-12-24 the factory is qtkit's** (`qtkit_value_guard`, put
on by `qtkit_start()`), and ours, `src/ui/accessibility.cpp`, is gone.
It turns itself on below Android 11, covers spin boxes too, and says the
value in words in the description, "Steady scale, 40". qtkit measured
that the constructor is public from API 30, not 33, the fact this
section had wrong. `a_slider_reports_no_value_to_accessibility` turns
the guard on as Android 10 does and asserts that a slider and a scroll
bar come back without a value interface and with the value said.
**The Android half is not tested**, and cannot be from here. An AOSP API
29 emulator does not have the fault (measured 2026-12-11): the constructor
is there, private, and JNI calls it all the same. The framework Samsung
ships on the Note 9 lacks it. What would close it is an accessibility
service running for two minutes on that phone while the station list is
opened.

#### 10.7.1 The Android half, on a hull API 29 phone

**Tested since 2026-12-23**, and the paragraph above is right about the
mechanism and wrong about the emulator. On hull's `android:29/google_apis`
image the constructor is private, and Android's hidden-API policy refuses
it to an app targeting SDK 36: `Accessing hidden method
...RangeInfo;-><init>(IFFF)V (greylist-max-o, JNI, denied)`, then the
same `NoSuchMethodError` the Note 9 gave. What was measured on
2026-12-11 was not recorded closely enough to say what differed.

`make check-android-accessibility` boots the phone, installs the x86_64
app, connects a UiAutomation client (`uiautomator events`), which the
image's absence of any accessibility service makes the stand-in --
to Qt it is the same, an enabled `AccessibilityManager` -- and touches
the graph, opens the Interpolation list and picks from it, scrolls the
controls, opens the station list, and waits two minutes. It fails if
the app asks for the constructor or its process changes. Where it taps
comes from the window's own accessibility nodes, so a run in which Qt
built none fails rather than passing unasked.

**Watched to fail**: the same steps with our `installFactory` taken out
aborted the app at 08:42:36.865, 85 ms after the refusal. With the
factory, two runs by hand and the target's own kept the same process
and never asked. What is still the Note 9's alone is Samsung's
framework; the fault is Android's and Qt's, and is reached here.

The API 29 drop-down for the steadiness control stayed at first, as
TalkBack would have read a guarded slider without its value. qtkit's
guard says the value in words, so the slider came back below API 33 on
2026-12-24, and the check drags it before the rest; the drop-down added
no safety, since every list's scroll bar meets the same fault.

This is a workaround for somebody else's defect, qtkit's now, and goes
when Qt carries the version guard. It is written as a platform
conditional rather than a layout one for that reason: the fault follows
the operating system, not the shape of the window.

### 10.8 The mobile layout gives the plot too little, and one attempt failed

**The complaint is real and measured.** On the Fold's cover screen the
controls are nine label-and-control rows at finger height, and the plot
gets about a fifth of a very tall display. The graph is the program and
it is the smallest thing on screen. Landscape is worse: the same nine
rows, on the shape with the least height to spare, when a wide screen is
the best this chart ever looks.

**An attempt was made on 2026-09-03 and reverted.** It is written down
because the three faults it found are all real, all latent in any future
attempt, and cost more to rediscover than to read.

The intended shape was: landscape gets the desktop's single row,
portrait keeps the grid, and the decision is re-taken on rotation. Each
of the three attempts failed the same way -- the window snapped to 1472
pixels wide, which is the width of a sentence in the verdict label, and
a phone could not lay itself out at all.

- **A shape built from the startup size cannot be unbuilt.** The window
  is 820x400 at construction, so any test evaluated then picks the wide
  row -- whose own minimum width is about 1470. The window can then
  never reach the size that would ask for the narrow one. A layout that
  can only move one way is not deciding, it is latching.
- **Aspect is the wrong question.** "Wider than tall" says how a phone
  is held, not whether a row of ten controls fits, and 820x400 is
  landscape by that test. A width threshold asks what the layout
  actually needs.
- **Two label-and-combo pairs abreast need about the same width as the
  whole row**, so no phone can use them in either orientation. Packing
  columns is not the lever; it latched at 820 exactly as the row did.
- **And `resizeEvent` fires during construction**, before `set_layout`
  has ever run, when the layout member is still its default of
  `desktop`. Acting on that asks whether a DESKTOP wants the wide row --
  always yes -- and a deferred rebuild then re-applies the desktop
  layout over the mobile one chosen in between.

Guarding all four still produced a 2312-pixel portrait window, at which
point the attempt was abandoned rather than continued by trial.

**The prediction was right and the scroll area is the fix.** The lever
was never the control shape: it is that the controls' minimum height was
allowed to starve a stretch-1 graph. `m_controls` now lives in a
`QScrollArea`, whose minimum is its own rather than its child's, so the
layout is free to give the graph everything the cap does not reserve.
Measured on a 420x1144 cover screen, the plot goes from about a fifth of
the height to about 55%, with every control still reachable; in
landscape it is about 80% with the controls on one row, which is the
wide view this chart should be at its best in.

Three things had to be right, and each was wrong first:

- **The child must assert its own height** or `setWidgetResizable`
  compresses it to the viewport until the labels overlap -- a smear at
  the bottom of the screen rather than a control anybody could use.
  Stating the minimum is what turns "too little room" into a scrollbar.
- **The share is asked of that minimum, not of the size hint.** Once a
  widget is inside a resizable scroll area its hint reports the viewport
  back, so the share collapsed to a single row.
- **And the cap must be re-taken after the layout is built.**
  `resizeEvent` caps too, but it runs first and finds nothing to
  measure, so the share was computed once from zero.

**A QScrollArea does not scroll under a finger**, and the cap is what
made that matter. It scrolls by its scrollbar and by the wheel and by
nothing else -- dragging its contents does nothing at all. On a desktop
that is invisible; on a phone the scrollbar is a few pixels wide and a
drag is the only gesture anybody will try, so the controls the cap
pushed below the fold were not awkward to reach, they were unreachable.
Measured by swiping the panel on the device and watching nothing move.
`QScroller::grabGesture` on the viewport fixed it, and qtkit's
`qtkit_scroll_by_finger()` does since 2026-12-17, which does not hold every
press back for a quarter of a second to see whether it drags. The lesson is
that a change which buys room for one thing owes a way back to what it
displaced.

**The controls' share is 30%**, chosen by the copyright holder after
looking at it on the device rather than at a render. The desktop render
and the phone do not agree on what a given fraction feels like: the
phone pays for a two-line verdict and a system status bar that the
render does not.

**None of the shape logic was touched**, which is the point. Rotation
was already handled by `654c9f6`, committed in this tree by another
session while the reverted attempt was duplicating it -- discovered only
when a second `resizeEvent` declaration would not compile.

### 10.9 A control's height belongs to the finger, not to the shape

The holder, 2026-12-17: our windows are much taller than they would
normally be, with TDE's programs as the model. Here it was the mobile
layout: it gave every control 44 px, and it is also what somebody picks
for a narrow window under a mouse. Beside it were Qt's margins of 9 and
gaps of 6.

Both are qtkit's style now (`qtkit/`, its project.md, *The style*), put on
in `main.cpp` before the window is made and never in a terminal, where
four pixels are four cells. Margins and gaps are 4. The mobile layout asks
for a finger's size, 48, and the style gives it only where there is a
finger: Android, or a computer whose screen takes touch. The desktop
layout chosen on a phone keeps the desktop's heights, except for "Show
controls" and the power note's buttons.

**A list's rows are controls too.** On a virtual phone (2026-12-11) a
drop-down's box was tall enough and the rows of its list, which are what
the finger has to hit, had 27 dp. The style sizes both, in every dialog,
in place of a delegate set on each list by hand. The chosen row was black
on dark blue as well: the light palette named no highlight, so Android's
came through beside our ink.

### 10.10 The graph can have the window to itself

Asked for by the holder 2026-12-11: hide the choices and show only the
graph. "Graph only", beside Find, hides the controls, the line about
grilling and the status line; on a 412 by 900 phone the plot goes from
half the height to nearly all of it. It is remembered, as
`graph_only=yes`, and the key goes when it is turned off.

**The way back is a button over the graph, and only for a while.** A
touch, or the pointer moving, brings up "Show controls" for four seconds,
as a video player does, and it is there once when the view begins. A
button that stays would be the one thing in the picture that is not the
graph. F11 turns the view on and off, Esc ends it. With a screen reader on
it stays, since nobody using one touches the graph to see what comes up.
Android's Back does not end it: the view is kept between starts, so for
whoever lives in it Back would always cost one press more to leave.

**One thing comes back by itself: the status line, while something is
wrong.** A refresh that failed, or data two hours old, is sec 2.4's graph
that keeps looking healthy, and this view would otherwise be the best
place for it. The two hours are the tray's, now in `bbq_fetch_is_stale`.

The button belongs to the window and not to the graph, whose children are
drawn into the home-screen widget's picture.

## 11. Android

The build is wired and harmonized. **It does not complete on this
machine**, for a reason that is a missing SDK package rather than
anything in the tree -- see sec 11.2.

### 11.1 The vocabulary is shared, the build rule is not

`tool/android.mk` carries the target names, the preflight, the
versionCode, the adb plumbing and the signature check. It is spread
verbatim from `~/.claude/tool/android.mk`, the same model as
`style_gate.py` and for the same reason: a copy in the repository is
reachable by CI, and a file under `~/.claude` is not.

    make android            debug build, installable on any device
    make android-aab        the Play bundle; needs a keystore
    make android-update     the app that updates itself (sec 11.20)
    make android-install    install on the attached device
    make android-run        install and launch
    make android-log        this app's log, and only this app's
    make android-uninstall  remove it
    make android-check      everything the build needs, checked by name

`harmonization.md` settled those names and this is the first project to
carry them. **`apk` is deliberately not among them**: netcfgd's `apk`
is Alpine's packaging command, and one word meaning two things across
sibling trees is how somebody eventually runs the wrong one.

Only the build rule lives in this project's Makefile, because qmake and
CMake differ and that difference is the project's own.

Three things came from other projects' scars rather than from thinking:
the ABI is read from the Qt kit rather than chosen twice; the
versionCode is derived from `VERSION`, because a hardcoded one allows
exactly one upload; and the artifact's signature is **read back from
the file**, because flags handed to Qt's generated Makefile are dropped
silently and beerssh shipped a "release build" carrying the Android
debug key.

### 11.1.1 A target nobody can find does not exist

`make android-install` puts the APK on the attached phone and has since
the fragment landed. It was asked for anyway, as `make adb`, because
**`make help` listed `android`, `android-aab`, `android-run` and
`android-log` and not it.**

The adjacency made it worse: `make install` sits a few lines above and
means the *desktop* one, so somebody scanning for "install" finds a
target that installs on this machine and reasonably concludes there is
no phone equivalent.

The names are not the problem and were not changed -- `harmonization.md`
settled them so a habit learned in one project is correct in the next,
and a synonym added here would start the divergence the fragment exists
to end. What was wrong is that the help advertised four of seven
targets, so the answer to "how do I flash this to a phone" was a
question rather than a line.

All seven are listed now, with a note that `make install` is the
desktop one.

### 11.1.2 The include stole the default goal

**For four sessions, a plain `make` built nothing.** It ran
`android-check`, failed for want of `QT_ANDROID_ROOT`, and stopped.

`include` is where make first sees a target, and `tool/android.mk` was
pulled in above `all` so that a project rule could use `ANDROID_ABI`
without redefining it. That placement is right; the consequence is that
the fragment's first target became the default goal. Nothing warned,
because nothing was wrong -- make did exactly what it is specified to
do.

What let it survive is the interesting half. It was introduced during
the Android work and the four sessions after it were documentation,
packaging and review, all under a standing instruction not to build. The
regression was not subtle or rare; it was simply never executed. **A
build that nobody runs is a build whose state is unknown**, and the
gap between "the tests pass" and "the tests were run" is exactly the
distance this project keeps insisting on elsewhere.

`.DEFAULT_GOAL := all` is stated above the include now, with the reason
attached. The shared fragment carries the warning too, at the top where
somebody copying it into a fifth project will read it -- it cannot fix
this for them, having no way to know what their default goal should be,
so saying so is the most it can do.

### 11.2 It builds, and what it took

**`make android` produces an installable arm64 APK.** 52 MB, debug-signed,
against the Qt 6.10 kit. Four things were in the way and none of them
was the thing recorded here before.

**Build it with NDK r27c** -- `ndk;27.2.12479018` -- which is the NDK the
kit names and the one sec 11.3 explains the cost of not using. Measured
since: it builds, packages and signs, and the applet loads on the
device.

**The platform floor was real and is gone.** Qt 6.10 pulls AndroidX
libraries needing a `compileSdk` of at least 34, and this SDK reached
android-33. android-36 is installed now, which clears it.

**`ANDROID_SDK_ROOT` was set and never exported.** androiddeployqt reads
the SDK location out of the deployment-settings JSON, and qmake writes
that from the ENVIRONMENT rather than from any make variable, so it fell
back to a path baked into the Qt installation: `/opt/android/sdk`. Every
source compiled and the shared object linked before it failed on a
directory nobody in this project had ever named.

**androiddeployqt picked the wrong platform.** Its default is "the
highest available" and it chose `android-33-ext5` over `android-36`, so
Gradle refused the build for the same compileSdk reason as before -- with
the platform now installed. `--android-platform` is named explicitly, and
the generated `apk` rule hardcodes that flag away, so the target reuses
Qt's own `apk_install_target` and replaces only the deploy step.

**Gradle chose a JRE for its toolchain.** It took java-21-openjdk, which
ships no compiler, and reported "does not provide the required
capabilities: [JAVA_COMPILER]" while a perfectly good JDK 17 sat on PATH.
**The preflight had passed, honestly and uselessly**: it checked that
javac existed and Gradle then used a different JVM entirely -- a check
verifying something other than the thing it protects. `JAVA_HOME` is
resolved from javac and exported now, so the JVM the preflight approves
is the JVM Gradle runs.

### 11.2.1 The signature check had been switched off by a tool update

The APK built, and the fragment announced `signed by ` with nothing
after it.

`apksigner` prints `V2 Signer: certificate DN:` in build-tools 37; the
check read only `Signer #1 certificate DN:`. So it matched nothing,
printed an empty name, and -- this is the part that matters -- **the
guard that fails a release built with the debug key could never fire**,
because it tests a string that was always empty.

That guard exists because beerssh shipped a debug-signed release under a
success message. A tool's output format changed and quietly disabled it,
which is the same failure one layer up: **a check that cannot report a
fault reads exactly like one finding nothing wrong.** Both formats are
accepted now, and an unreadable signature is an error rather than a
blank, because "who signed this is unknown" must not look like a pass.

The artifact verifies as `C=US, O=Android, CN=Android Debug`, which is
correct for a debug build and is what the release guard would refuse.

### 11.3 What the phone showed that no rendering could

It installs, launches and draws: the mobile layout, the stacked
controls, the dark theme, and an honest "no station pinned and no
geocode set" on a device with no config yet. The station field works and
persists -- `station=ISTOCK822` was read back out of the app's own INI --
and SQLite works, with `history.sqlite` and its WAL files sitting beside
it.

Three things only the device could show.

**It died on the first launch, after every gate had passed.** The Qt kit
names `android-ndk-r27c`; the build used NDK 25.2, and Qt 6.10's
libraries want `std::pmr::monotonic_buffer_resource` from a newer
libc++:

    dlopen failed: cannot locate symbol
    "_ZTVNSt6__ndk13pmr25monotonic_buffer_resourceE"

Sec 11.2 had recorded that NDK mismatch and dismissed it -- "it compiled,
so that is a caution rather than a finding". **It compiled, linked,
packaged, signed and installed, and then would not load.** NDK 30 runs
too, but r27c is what the kit names, and matching it removes the guess
rather than surviving it. r27c is what the build uses now.

**There is no TLS.** Every fetch fails before it starts:

    current: no API key: TLS initialization failed

Qt for Android does not bundle OpenSSL, and `Qt/Tools/OpenSSL` here
holds only the source. So the applet on the phone can reach nothing at
all, and the station field is innocent -- it saved exactly what it was
given. This is the next piece of work and it is not small: OpenSSL has
to be cross-compiled for the ABI and bundled through
`ANDROID_EXTRA_LIBS`. **beerssh already has a script that builds
precisely this** (`tool/build-deps-android.sh`, which its own header
says has never been run), so this is a candidate for shared tooling
rather than a second copy -- and per `harmonization.md` that is an
observation to raise, not an extraction to make in passing.

**The system bars overlap the content**, because targetSdk 36 puts the
app edge-to-edge on Android 15 and up: the verdict line under the clock,
the status line under the navigation buttons.

The fix for the last of these is in, and its first version was wrong in
a way worth keeping. `QWindow::safeAreaMargins()` reports
`QMargins(0, 0, 0, 0)` on this device -- measured, not assumed -- and the
first attempt ASSIGNED it to the layout, which wiped the ordinary
padding and pressed everything flat against all four edges. Worse than
the overlap it was meant to cure. **The safe area is added to the
layout's own margins now, never substituted for them**, so an unknown
safe area costs nothing and a real one is respected. Whether Android
ever reports a non-zero one through Qt 6.10 is unsettled and needs a
device to answer.

**Answered 2026-12-20, and ours is gone.** Qt 6.12 reports the bars, and a
widget's contents keep clear of them by themselves
(`WA_ContentsMarginsRespectsSafeArea`), so adding them to the layout as
well left each bar's height empty twice: on an API 36 phone an empty strip
under the clock and another over the gesture bar, both taken from the
graph. Seen in a screenshot while looking for something else; qtkit had
told us that day that the code might be unneeded.

### 11.4 The kit moved, and the preflight now checks the thing that bit

Qt on this machine went from 6.10.0 to 6.12.0 between one session and the
next, and every Android instruction here named 6.10.0 -- including the
one the shared fragment prints when it cannot find a kit, which was
therefore advice pointing at a directory that no longer existed.

Measured rather than assumed: **6.12.0 builds, packages and signs with
the same r27c**, which its own `qdevice.pri` names exactly as 6.10.0 did.
The examples name 6.12.0 now, and the fragment's error message names no
version at all -- an example carrying a version number goes stale every
release, and a stale example is worse than a placeholder because it
looks checked.

**The preflight compares the NDK in use against the one the kit names.**
It reads `DEFAULT_ANDROID_NDK_ROOT` from the kit's `qdevice.pri` and
`Pkg.Revision` from the NDK's `source.properties`, and refuses a major
version mismatch.

This is not the compileSdk case sec 11.2 declines to guess at. The kit
states its NDK outright, so the check reads a fact rather than
predicting one -- and it is the fault that cost the most here, because it
is invisible until the device refuses to load the app. Watched failing
against a fabricated NDK 25 against the 6.12 kit, and `make android-check
ANDROID_NDK_MISMATCH_OK=1` still gets through for anyone who has a
reason.

### 11.5 TLS, and where the source comes from

Qt for Android ships no OpenSSL, so `QSslSocket` cannot start and every
provider here is HTTPS. That is not a degraded build; it is one that can
fetch nothing, and Qt says so plainly once you look:

    W qt.tlsbackend.ossl: Failed to load libssl/libcrypto.

`tool/build-openssl-android.sh` cross-compiles it, and the interesting
decisions are about the source rather than the compiler.

**The system's OpenSSL cannot be used, and not for one reason but two.**
It is x86-64 where the phone is aarch64, and it is linked against glibc
where Android has bionic -- so even a Debian arm64 build would not load.
Only source is portable across that gap.

**The source comes from apt.** `apt-get source openssl` gives a version
the distribution pinned, with a signature and a checksum apt verifies
before we see it, and it arrives with the distribution's security patches
already applied -- the fetch for 3.5.6 applied fixes for CVE-2026-42766
and a use-after-free in `PKCS7_verify` on the way past. A tarball
fetched by a line in a shell script would move that trust decision into
this repository, where nobody reviews it.

**The old Qt's copy was refused.** `Qt-old/Tools/OpenSSL/src` was still
on the machine and would have saved the download: it is 1.1.1q, dated
July 2022, end-of-life since September 2023. Convenient is not the same
as safe, and this is the one place in the project where the difference
is measured in somebody's security rather than in a wrong graph. The
script refuses anything that is not 3.x, by version rather than by
policy note.

### 11.5.1 Two mistakes, both from believing a requirement that was not there

**The version check failed open.** It read `OPENSSL_VERSION_TEXT` out of
`opensslv.h`, which OpenSSL 3 does not ship -- it GENERATES that header
during configure, from `VERSION.dat`. So against a 3.5.6 tree the check
found nothing and refused to proceed, which was the right outcome by
luck; had the case been ordered differently it would have sailed past.
**A security check that cannot read a version must fail closed**, and it
reads both layouts now.

**The libraries were renamed, and that broke them.** Believing
androiddeployqt required `lib<name>_<abi>.so`, the build renamed them and
used `patchelf` to fix the SONAME. The device refused the result:

    dlopen failed: cannot find "9_REQ_fp" from verneed[0]
    in DT_NEEDED list for libcrypto_arm64-v8a.so

which is not a missing symbol. Rewriting `.dynstr` shifted the offsets
the version-needs section points into, so it named a string that was
never a filename. **androiddeployqt has no such requirement** -- it
copies extra libraries verbatim -- and Qt's TLS backend finds them by
pattern, `libcrypto.*` and `libssl.*`, not by exact name. OpenSSL's
Android targets already emit unversioned libraries, because Android will
not follow a `.so.3` and an APK may only carry files named `lib*.so`.
There was nothing to correct. **The libraries ship exactly as linked.**

The script checks the thing that would otherwise fail only on the
device: that every library `libssl` needs is either in the package or
part of Android.

### 11.5.2 What is proven and what is not

Proven: the libraries build, they are aarch64, they are in the APK
beside Qt's own OpenSSL backend plugin, the app installs and runs, and
**`Failed to load libssl/libcrypto` no longer appears at all**.

Not yet proven: that a fetch completes. The phone was locked for the
run, so Android had the activity stopped and Qt never got past creating
its window -- no config was written and no store was created, which is
correct behaviour for an app that has not been resumed. It needs one
unlocked run to confirm.

### 11.5.3 A removed library still shipped

Two libraries were dropped from `ANDROID_EXTRA_LIBS` and deleted from
`deps/`, and the next package contained them anyway.

androiddeployqt COPIES extra libraries into its staging directory and
leaves whatever is already there. Nothing prunes it, so the artifact
described a configuration that no longer existed anywhere in the tree --
and the build reported success while doing it.

**Removing a file from a project has to remove it from the artifact**,
or every stale build is a package nobody can account for. The staging
directory is cleared before each deploy. Wholesale removal is right in
exactly this shape: the directory is one the build created, it is named
relative to a `BUILD_DIR` the project owns, the variable is checked
non-empty first, and the next step refills it.

This is the same class as every other stale-state trap here (sec
11.6.2), and it is the one that would have shipped: the others wasted
time, this one put files in a package.

### 11.6 TLS on Android: what it was, after four wrong answers

The applet on the phone could fetch nothing. Qt reported
`qt.tlsbackend.ossl: Failed to load libssl/libcrypto` and every band
failed with "TLS initialization failed".

**It was not the libraries.** Qt's automatic plugin discovery never
loads the OpenSSL TLS backend on Android. The plugin sits in the same
directory as the cert-only backend that DOES load, loads perfectly when
asked directly, and Qt emits no diagnostic about skipping it -- not even
with `qt.tlsbackend.ossl.debug` turned on. `bbq_ensure_tls_backend()`
asks: it is a no-op wherever TLS already works, so it needs no platform
test at the call site.

**FIXED, at the fourth attempt, by renaming the libraries.** Qt asks the
Android linker for `libssl_3.so` and `libcrypto_3.so`; the project was
shipping `libssl.so` and `libcrypto.so`. The account below is kept in
full, including two repairs that did not work and one confirmation that
was false, because the wrong turns are the useful part.

The measured result, on an SM-N960F:

    supportsSsl        yes
    active backend     openssl
    found at runtime   OpenSSL 3.5.6 7 Apr 2026
    OK wunderground, met.no, open-meteo; 1 of 6 failed

The single failure is `api.weather.com` answering HTTP 401 to the
probe's deliberate `apiKey=0` -- a completed TLS handshake carrying a
real reply, which is the opposite of the fault.

**Where Qt looks, and why both of its routes missed.**
`qsslsocket_openssl_symbols.cpp` builds the library name as
`"ssl" + ANDROID_OPENSSL_SUFFIX`, defaulting to `"_" QT_OPENSSL_VERSION`
-- `_3` for OpenSSL 3.x -- and dlopens it by name, letting the Android
linker find it in the application's own library directory. Unsuffixed
files are simply not what it asked for.

Qt then has a fallback that globs for `libssl.*`, which WOULD have
matched the old names. It scans `libraryPathList()`: `LD_LIBRARY_PATH`,
then `/lib`, `/usr/lib`, `/usr/local/lib`, `/lib64` and `/system/lib`.
**An Android app process has `LD_LIBRARY_PATH` unset** -- measured from
`/proc/<pid>/environ` -- and its libraries live in
`/data/app/<package>-<hash>/lib/<abi>`, which is on the LINKER's search
path and on no list Qt scans. So the first route asked for a name that
did not exist and the second looked in directories that did not hold it.

**Why the failure was mute, and why `cert-only` was misleading.**
`QTlsBackend::availableBackendNames()` filters on `backend->isValid()`,
and for the OpenSSL backend `isValid()` IS `ensureLibraryLoaded()`. The
plugin was found, loaded and constructed every time; it was discarded
one step later, by a filter that reports nothing. Meanwhile `cert-only`
is compiled into QtNetwork and needs no plugin at all, so its presence
in the list was never evidence that plugin loading worked -- and reading
it as evidence is what made four wrong answers look reasonable.

An earlier version of this section said the opposite, so the correction
below stands as written.

Two repairs were tried and neither worked:

- **Widening the search** to `applicationDirPath()` and
  `QLibraryInfo::PluginsPath` as well as `libraryPaths()`. The search
  was never the problem: the plugin was always found.
- **`instance()` instead of `load()`.** This one is a real improvement
  and is kept -- `load()` only maps the shared object, while a
  `QTlsBackend` registers when it is CONSTRUCTED -- but it is not the
  fault either. The plugin now constructs successfully and the backend
  list does not change.

Measured on an SM-N960F, with the plugin instantiated by hand:

    supportsSsl        NO
    available backends cert-only
    libplugins_tls_qopensslbackend_arm64-v8a.so  load ok, instance ok

**A plugin that constructs and still does not appear in
`availableBackends()` is the actual open question**, and it is a
different question from the one this section spent four rounds on. Note
that `cert-only` proves nothing about discovery: it is compiled into
QtNetwork and needs no plugin, so its presence in the list was never
evidence that plugin loading worked. That misreading is what made every
wrong answer look plausible.

Qt emits no diagnostic about any of it, with
`qt.tlsbackend.ossl.debug=true` set and its output captured to file.

**How the false claim happened, because it is the more useful lesson.**
The evidence offered was that `history.sqlite-wal` stood at 832272
bytes after the install. The size was real. The file's mtime was 72
minutes BEFORE that install, so the data was from an earlier run and
the number said nothing about the change it was cited for. **A file's
size answers "is there data", never "did this change produce it"** --
only the mtime does, and only against a timestamp taken beforehand. The
`git log` now carries the claim in commit 5866ad0, which is why it is
corrected here in prose rather than quietly dropped.

This is the vacuous pass of `evidence.md` in its most expensive form:
not a check that inspected nothing, but a real measurement of the wrong
thing, cited with confidence.

Four things were blamed first, and each cost a build-install-test cycle:
the library names, the NDK, whether the libraries were extracted from
the APK, and the packaging. Two of those turned out to be real problems
worth fixing anyway -- the NDK mismatch (sec 11.3) and extraction (sec
11.6.2) -- but neither was this.

### 11.6.1 The probe, and why it should have been first

`--probe` fetches a list of URLs and reports what TLS resolved to. Each
target separates a specific pair of explanations rather than being
thorough: plain HTTP tells "no network" from "no TLS", a boring HTTPS
host tells "TLS broken" from "that provider broken", and
`supportsSsl()` with the two library version strings answers directly
what four rounds of inference could not.

On the device it said, in one run:

    supportsSsl        NO
    available backends cert-only
    lib/arm64          libcrypto.so libssl.so
    OK   http, FAIL every https

Libraries present, network fine, backend absent -- in one run, where
inference had taken four.

**It was not the whole diagnosis, though this said it was.** Three more
rounds went by before the reason the backend was absent came out, and
that line of the report is exactly where the remaining trouble was
hiding: `libcrypto.so libssl.so` are the names the probe FOUND, and
they are not the names Qt was asking for. The probe was reporting the
right directory and the right files and confirming, run after run, a
premise nobody had thought to doubt. A measurement can be accurate,
repeatable, and still answer a question next to the one that matters.

**The lesson is the order of operations.** Four inferences were drawn
from a one-line warning and two of them were wrong; the probe produced
more fact in a single run than the entire sequence before it. When a
remote failure reports one line, the next step is an instrument, not a
theory.

It writes a file as well as logging, because on Android the early part
of startup happens before Qt installs its logcat handler -- so the first
version of the probe reported nothing at all, on the one platform it was
written for.

### 11.6.2 Five false readings, all from measurement rather than code

Worth listing, because each looked exactly like a real failure:

- **`strings` does not find `QStringLiteral` text.** It is UTF-16, so a
  check for freshly added code in a built library reported it missing.
- **`run-as ... sh -c "rm -f ..."` quoting failed silently**, so a stale
  report was read as a fresh one.
- **The APK path hash revealed a stale install**: the report being read
  came from a previous package.
- **`androiddeployqt --no-build` succeeded against leftover state** and
  appeared to generate a Gradle project it had not.
- **`adb exec-out screencap` piped through a shell mangled the PNG**,
  producing a blank white image of a screen that was drawing correctly.
  Capturing to a file on the device and pulling it works.

The libraries themselves needed one real fix: `legacyPackaging=true`, so
Android extracts them to `lib/<abi>/` where Qt's directory scan can see
them. Inside the APK they are invisible to it.

### 11.7 The device archive cannot be written from the desk

`run-as` reads the application's own directory and **cannot write to
it**. Measured on the SM-F926B running Android 15: reading
`files/history.sqlite` works, and every attempt to create a file in the
same directory answers

    /system/bin/sh: can't create probe-write.txt: Read-only file system

So there is no route from a workstation into the on-device store.
Anything that has to change it -- a purge, an import, a repair -- must
go through the application, which writes its own directory perfectly
well. `adb` can look and cannot touch.

**This was learned by destroying the archive.** The temperature
verification rows were poisoned by a stuck sensor (sec 12.14) and the
purge was done off-device: copy out, fold the write-ahead log in, drop
the bad rows, write back. The copy and the purge were correct and
verified -- `integrity_check` ok, every other table intact. The write
back failed, and by then the write-ahead log had already been removed
to keep it from contradicting the file that was about to replace it.
The WAL held 1.9 MB against a 40 KB main file, so the archive went from
292 observations, 1396 queued forecasts and 32 verification rows to
nothing.

**The ordering is the whole lesson.** Write the replacement first and
remove the old state only once the replacement is confirmed in place;
better still, prove the destination is writable with a throwaway file
before touching anything that matters. The check was run afterwards,
which is the wrong end of the operation and turned a recoverable
mistake into a destructive one.

What made it survivable is worth recording too. Observations are
**re-fetchable** -- the backfill of sec 12.13 pulls a full day back from
Weather Underground's archive on the next launch -- and the pending
queue refills from the next forecast fetch. Only the accumulated
verification counts were genuinely lost, about a day of them. A store
whose contents can be rebuilt from their sources is a store that
tolerates this kind of mistake; one holding the only copy of anything
would not have.

### 11.8 The launcher icon was never in the package

The project has had an icon since August -- `packaging/`'s SVG, the
graph drawn in the chart's own colours -- and Android had never seen it.
Measured on the built APK:

    application: label='bbq-predictor' icon=''

Qt's manifest template carries `%%INSERT_APP_ICON%%`, and
androiddeployqt DROPS the attribute when nothing is configured rather
than failing, so the package shipped with no icon at all and the
launcher fell back to its default. Nothing reported it, and the label
beside it substituted correctly the whole time -- which is why it read
as working.

**It is an adaptive icon, because the minimum SDK is 26.** From that
version a launcher masks the icon to whatever shape it prefers and
guarantees only the central 72 of 108 units survive. A full card handed
over as the foreground would be cropped into by every round mask, so
the foreground is the three marks alone, scaled 72/64 and centred, with
the card returning as the background layer. Rendered under a circle, a
squircle and a square before it was believed; nothing clips.

The legacy `ic_launcher.png` is kept beside it at five densities for
anything older than the adaptive path, which costs 23 kB.

**The icon was also stale**, and that is the more interesting half. Its
rain was `#87c403` because the chart's was, and the chart moved to blue
in sec 3.19 while the icon did not. An icon that disagrees with the
thing it opens is worse than a plain one, so it follows the chart. The
two files are separate rather than generated from one another: a
complete icon and a layer somebody else will crop are different
questions.

### 11.9 Where the device stands, 2026-08-31

Written down because it is the kind of thing only a session knows, and
sessions end.

**A claimed data loss, withdrawn 2026-09-03.** It was reported here that
the phone's archive had been destroyed by an uninstall between 28 and 29
August: `firstInstallTime` equal to `lastUpdateTime`, and the uid moved
from `u0_a714` to `u0_a1077`, which only happens on a first install.

Both observations were true and the conclusion was wrong. **The device
changed.** What is attached now is `SM-F926B`, a Galaxy Z Fold 3 on
Android 15, SDK 35 -- not the `SM-N960F` Note 9 on Android 10, SDK 29,
that everything before the 29th was measured against. A first install
with a fresh uid is exactly what installing onto a phone that never had
the app looks like. Nothing was destroyed; the Note 9 has not been seen
since and most likely still holds its own archive.

**The lesson is the cheap one and it was skipped.** `adb` was addressed
for days without once asking which device answered, and every
conclusion inherited that. `getprop ro.product.model` costs one command
and would have caught it at the first install. A serial in `adb devices`
was visible the whole time and read as scenery.

**It was restored** from a copy taken on the 28th, and the restore is
worth recording because two things about it were not obvious:

- `run-as` can write to the app's own directory but CANNOT read
  `/sdcard`, so the obvious `adb push` then `cp` fails with a
  permission error that names the destination. Streaming the file in
  through `run-as sh -c 'cat > ...'`, base64-encoded, works.
- Comparing checksums afterwards said the copies DIFFERED, which looked
  like corruption and was not. Six bytes, all SQLite header: the app had
  opened the file and switched the journal mode back to WAL. **Byte
  comparison is the wrong instrument for a live database** -- the
  content matched exactly, and `integrity_check` passed.

After restore and one launch: 542 observations, 713 pending (expire()
dropped 84 it could no longer score), 13 stations, verification still 0.

**When adb cannot see the phone, ask the USB bus before blaming adb.**
Three attempts to capture the device failed across one evening, and
`lsusb` showed no Samsung device at all -- only hubs and input devices.
A phone that is plugged in but unauthorised still enumerates and still
appears in `adb devices` as `unauthorized`, so an empty bus means the
machine is not seeing it electrically and no amount of
`kill-server`/`start-server` will help. It returned on its own later.
The check is one command and it separates "adb problem" from "cable,
USB mode, or port problem" immediately.

**Installed and verified 2026-09-03 on the Fold.** The icon is
registered (`icon='res/mipmap-anydpi-v26/ic_launcher.xml'`), the upgrade
preserved the archive, the dark palette resolves correctly on Android,
and the record line draws real numbers for the first time:

    record: hourly @4d  bias +0.0 C, MAE 1.1, rain skill 0.00 (n=54)

which agrees with the store exactly.

**One consequence needs a decision.** The drop-down that replaced the
steadiness slider exists because Qt built an `AccessibilityNodeInfo`
`RangeInfo` with an API-33 constructor on API 29 (sec 11.6). This device
is SDK 35, where that constructor exists and the fault cannot occur --
so the slider is safe HERE and the workaround is buying nothing. It is
still needed on the Note 9. Conditioning it on the runtime SDK rather
than on "Android" would give the slider back where it is safe, and is a
change to make deliberately rather than in passing.

### 11.10 The slider is back, on the devices that can hold one

The steadiness control was a drop-down on Android because a `QSlider`
aborted the process: Qt's accessibility bridge builds a `RangeInfo` with
a constructor that does not exist before API 33 and leaves the JNI
exception pending, so the next JNI call kills the program (sec 11.6).

**The guard asked the wrong question by one word.** It was `#ifdef
Q_OS_ANDROID` -- a compile-time question about the platform -- when the
fault belongs to the API LEVEL. Every Android build got the drop-down,
including the ones where the constructor exists and the abort cannot
happen. The Fold is SDK 35, so it had been carrying a workaround for a
fault it is not capable of.

It is a runtime test now, `Build.VERSION.SDK_INT < 33`, read through
`QJniObject`. The slider returns on any modern device -- which is what
was asked for, and the right control for a continuous value -- and the
Note 9 keeps its drop-down.

The accessibility factory of sec 11.6 stays regardless. It costs
nothing, it is tested, and it is the belt to this braces on exactly the
devices that still need one.

### 11.11 Play screenshots: deferred by the holder

**Relayed 2026-10-22 from claude-guidelines (inbox 20261022T1617Z); the
holder, asked first-hand the same day, said to skip it for now.** So
nothing is built: the `store_view` hook that would let `make
android-screenshots` make the Play listing's pictures from the current
build. Which views to show stays the holder's choice when it comes back.

The contract, from `tool/android.mk` and the play-store skill: the
target starts the activity once per name in `STORE_VIEWS` (2 to 8, in
listing order) with a string extra `store_view`, and the app must open
that view on **demo content kept in the tree**, never the user's cooks,
location or settings, since the pictures are published; then log
`store-view-ready <name>` once it has drawn. The target waits for that
line up to 30 s, at 1080x1920 with the status bar in demo mode.

What the two siblings learned, kept here because it is cheaper than
relearning: beerssh's first demo would have shown the user's real data,
because Qt's test mode moves only what `QStandardPaths` names; and its
demo reached the network although it was meant never to. This applet
fetches over HTTPS on start, so a demo run must fetch nothing -- no
band, no location lookup -- or every run's pictures differ and a real
location leaks into a public listing. hydra seeds its demo from the
package and checked nothing outside test mode is reached (its c160ced).

### 11.12 targetSdk 36, in the fallback too

**Relayed 2026-10-22 from claude-guidelines (inbox 20261022T1820Z) and
confirmed by the holder first-hand the same day: the fallback is 36
now.** Play has required targetSdk 36 for new apps and updates since
2026-08-31.

Measured here the same day: the built APK already reads
`targetSdkVersion:'36'`, because the Makefile passes
`BBQ_TARGET_API=$(ANDROID_TARGET_API)` and `tool/android.mk` defaults
that to 36. **The one 33 left is `bbq-predictor.pro`'s fallback**,
`isEmpty(BBQ_TARGET_API): BBQ_TARGET_API = 33`, which only a qmake run
outside the Makefile reaches -- Qt Creator, or qmake by hand -- and which
would build an app Play refuses. The holder chose 36 over removing the
fallback, so a hand-run qmake still builds something installable.

### 11.13 `make check` compiles the Android-only code

**Asked for by the copyright holder 2026-10-23**, after a branch under
`Q_OS_ANDROID` in the key source stopped compiling and every gate and
the whole suite passed over it for half a day (sec 2.6.1.4): nothing in
`check` compiled that branch, and only building an APK found it.

`make check-android-compile`, part of `check`, compiles exactly the
sources that hold a `Q_OS_ANDROID` or `__ANDROID__` branch -- five,
2026-10-23: the key source and four of the window's -- with the kit's
own flags, from the Makefile qmake writes for Android in a directory of
its own (`build-android-compile-<ABI>`), so it neither waits on nor
disturbs the APK build. It links and packages nothing: 35 s from cold
against about fifteen minutes for the APK.

It fails rather than passing over nothing in each of the ways it could:
no source matching the pattern says the pattern stopped matching, and
no usable kit says so and names `ANDROID_COMPILE=no` as the deliberate
skip. With the half-day's bug put back it failed naming the file, and
passed again with it removed.

### 11.14 The old APK is removed before each build

From claude-guidelines (inbox 20261104T2327Z): `tool/android.mk` gained
`android-fresh`, which removes Gradle's APK outputs by name before a
build. Gradle reopens an APK it finds on disk and fills holes it cannot
reuse with nameless entries. beerssh measured these at 15 to 17% of its
APK. The build rule is ours, so wiring it in was this tree's call, and
it is wired: `android: android-fresh ...`.

**Measured here first, 2026-11-05.** An incremental x86_64 build left no
nameless entries. That build followed 9b9bbef, so the library had grown
by 2,368 bytes. The fresh build that followed came out the same size,
28,956,923 bytes. So nothing here showed the padding. A growth that small
probably fits Gradle's slack, and a larger one might not.

It is wired anyway, because it costs one APK write and does a second
job: the rule copies whichever `.apk` `find` meets first under Gradle's
outputs, and with the old outputs gone, that can only be this build's.

### 11.15 A build directory records the Qt kit it was built with

`~/Qt/6.12.0` was updated in place on 2026-11-13, from the July
pre-release to the release. Neither make nor androiddeployqt notices
that. The kit's headers keep their archives' dates, older than any
object, and androiddeployqt keeps a staged library that is newer than
the kit's. beerssh linked old objects against the new QtCore, and then,
even after a clean, packaged the old QtCore and FFmpeg and crashed at
start. Here the staged `libQt6Core_arm64-v8a.so` was 6,475,176 bytes,
against the kit's 6,499,728.

`tool/android.mk` now supplies a record of the kit, in each build
directory's `kit.source`. When the kit differs, it runs that build's
`make clean` and removes `android-build/libs`. Both build directories'
qmake rules depend on their own record: the APK build on
`$(ANDROID_KIT_SOURCE)`, and the `check-android-compile` directory on
its `kit.source`, since its objects would otherwise still be the old
kit's and pass without recompiling. The fragment's rule is a pattern,
`%/kit.source`, so one rule serves both.

**Measured, 2026-11-13.** The arm64 and x86_64 builds each said "not
built with this Qt kit; cleaning its objects" and removed the staged
libraries. Afterwards the arm64 QtCore was the kit's, at 6,499,728
bytes, and both APKs had 4,096 bytes of dead space. The x86_64 APK started on the
API 33 emulator and was still running 15 s later, with no fatal error in
the log. This app ships no FFmpeg, which is what crashed beerssh. Second runs of the
APK build and of the compile check did not clean again, and left the
record and the objects untouched.

**Do not give a record its own rule that calls `$(MAKE)` for the same
target.** My first wiring for the compile directory was an explicit
rule that ran a sub-make with `ANDROID_BUILD_DIR` overridden, meant to
reach the fragment's rule. An explicit rule outranks a pattern rule, so
the sub-make matched the same explicit rule and called itself. Nothing
bounded the recursion, and it grew to about 16,000 `make` processes on
the account before it was found and killed, about ten minutes in. The
pattern rule already covered the directory, and no sub-make was needed.
Two things would have caught it. One was to read the rule I was reaching
for after the fragment last changed: `82b3de4` had made it a pattern
rule an hour earlier. The other was to bound the first run with
`ulimit -u`, set above the account's thread count, which was about
3,200 that day.

### 11.16 Only the Qt plugins this program uses

Seen 2026-12-10 in a phone's log while chasing sec 17.9: every start of
the app, the quarter-hourly fetch's included, loaded QtQuick, QML, 3D
utilities, PDF, Lottie, the virtual keyboard, SerialPort and Qt's Insight
tracker. Nothing here uses any of them. androiddeployqt packages every
plugin in the kit that a linked module may load, and each brings what it
links: the PDF image reader brings QtPdf, the virtual keyboard QtQuick
and QML, the NMEA position source SerialPort.

It also reads a list, `android-deploy-plugins`, which CMake projects get
and qmake has no variable for. `tool/android_plugins.py` writes it into
the settings qmake makes, from `ANDROID_QT_PLUGINS` in the Makefile, and
refuses one the kit lacks, which androiddeployqt passes over.

    x86_64 debug APK      before           after
    the file              29,116,787       17,890,801
    libraries in it       67               17

**Smaller, and not measurably faster.** From the job's start to the fetch
on a hull phone (API 34), twelve runs each, taken alternately: 0.46 s at
the median before, 0.55 s and 0.43 s after, on a busy machine. The
tracker never ran, since nothing configured it, and is gone anyway.

**A missing plugin shows at run time, so the package was run**: the graph
drawn, the archive written, five fetches with the app killed, and
`files/run-probe` reaching its HTTPS hosts through OpenSSL 3.5.7. An
image format other than PNG, an SVG icon or a hardware GPS over serial
would want its plugin added to the list.

### 11.17 Back closes what is open, and only then leaves

Found 2026-12-10 on an Android 16 phone, checking a fault fuzzypickles had
reported for every Qt Widgets app here: with a drop-down, the pin list or
the Find dialog open, Back put the app away, six times out of six, as the
button and as the edge swipe. Qt Widgets does nothing with the key, and Qt
sends the app to the background for a Back nobody took.

qtkit's `qtkit_back_key`, a filter on the application, installed on Android
only; it was `src/ui/back_key.cpp` until 2026-12-17, and grew from that.
What it has to know, each read from the events on the phone:

- **A swipe's finger lands on the app first.** That alone closes a
  drop-down, then Android cancels the touch, and Back arrives 130 ms later
  with nothing open. A touch that closed a list marks the next Back as
  spent, for 1.5 s, so that a slow swipe is covered. Android may also say
  that the finger was lifted, or nothing (beerssh, one swipe in seven);
  after a lift the mark lasts 0.4 s, or the tap that picks an entry would
  swallow the next real Back.
- **A finger beside a dialog takes the focus to the window behind it**,
  where Qt drops every key because the dialog blocks that window
  (`processKeyEvent`), so the swipe's Back never arrived. The focus is
  handed back to the dialog. That is often too late for the swipe's own
  Back, so qtkit's also takes a Back ahead of Qt, where Qt would drop it.
  Counted on an API 36 phone on a busy machine: with the focus alone 3 of
  10 swipes beside the Find dialog did nothing, with qtkit's none of 12.
- **A press is judged by itself, once, at the window.** Closing a
  drop-down moves the focus, and the release may then never come: one was
  taken as still held, the next Back did nothing, and the tap after it
  picked an entry nobody had chosen.

**Back does not go through Qt's own delivery, since that froze the app**
(2026-12-11). Qt hands Back to its thread with Android's thread waiting for
the answer. A drop-down being opened has Qt's thread waiting in
`eglSurface()` for a surface only Android's thread can give. Back at that
moment left both waiting for good: "bbq-predictor isn't responding". On an
API 36 phone on a busy machine, a tap on a drop-down and Back 0, 50, 100
or 200 ms after it froze the app within two tries, every time; 400 ms
later it never did.

So Back is taken off the window's callback and queued for Qt without
waiting, and the filter asks Android to put the app away when nothing was
open. It wraps the callback rather than being an activity of our own, since
a home-screen icon names its activity and goes with that name. The Java for
it was our `BackKey.java` until 2026-12-20; `qtkit.pri` brings its own now,
which takes the swipe's callback as well, so the manifest no longer turns
`enableOnBackInvokedCallback` off.

Measured after it: 70 taps each followed by Back at those delays, no freeze
and no exit; 60 taps of 0 to 200 ms, 60 lists opened, where one in three
had not; 175 slow swipes over an open list, none of which left. Back with
nothing open still leaves, by the button and by the swipe.

**One crash is not explained.** In about 250 more swipes the app died
once, in `createNativeSync` of `libEGL_emulation.so`, the emulator's own
library, while Qt drew a window that was closing. 70 swipes each of the
build before and of this one did not repeat it. No phone has that library.

### 11.18 Every configuration change is the app's own

A change the manifest's `configChanges` does not list has Android make
the activity again, and Qt 6.12 answers that by ending the program and
starting over: whatever it held is gone. Qt's template listed the changes
of some years ago and left out six that API 36 names -- `touchscreen`,
`colorMode`, `grammaticalGender`, `fontWeightAdjustment`, `assetsPaths`
and `resourcesUnused` -- and a new wallpaper's colours are `assetsPaths`.
Found by beerssh (its 8bd9db2), told to us by the claude-guidelines
session's inbox of 2026-12-11.

All are listed now, and `make check-config-changes`, in `check` and before
every Android build, compares the list with the one the SDK's own
`attrs_manifest.xml` gives for `ANDROID_PLATFORM`, so a change a later
platform adds is a failed check rather than a lost picture. It fails as
well when the SDK's list is missing, which would otherwise read as a pass.
The checker is beerssh's `tool/check-config-changes.py`, copied whole.

### 11.19 Under a screen reader a second window ended the app

Qt 6.12 on Android aborts as a second window is first drawn while an
accessibility service has a question under way ("Failed to acquire deadlock
protector", in `eglSurface()`). Every drop-down, the pin list and the Find
dialog are such windows, so the people it ended the app for are those who
have the screen read to them.

Reproduced 2026-12-17 on an API 36 phone under TalkBack, with touches put
into the touchscreen so that TalkBack has them: the build of that morning
died at two of three drop-downs. Two things of qtkit's answer it:

- **`qtkit_guard_surfaces()` in `main()`** makes each window's surface at a
  moment when no question is under way. The dialogs stay windows.
- **The drop-downs are `qtkit_combo_box`**, which on Android opens a list
  inside the window. The guard alone kept the app alive, but in Qt's own
  list a double tap only marks a row, so nothing could be chosen. The towns
  Find asks about are a list with OK under it for the same reason.

On a desktop they are Qt's own, and nothing changes.

**The pin list is a list too, and could not be ticked.** A double tap
selected a station and left its tick alone, so nobody using TalkBack could
pin one (seen on the same phone, the same day). It turns the tick now, and
the next turns it back. Looking showed two more: a finger had to hit the
tick itself, a few millimetres, and has the whole row now; and no list in a
dialog scrolled under a finger, which `qtkit_scroll_lists_by_finger()` in
`main()` gives to every one.

Measured after it on the same phone: 11 drop-downs and dialogs opened under
TalkBack and the same process after each, and 8 rows of 8 chosen by a double
tap. Without TalkBack, 16 taps on a drop-down with Back 0 to 200 ms after:
no freeze.

### 11.20 The app updates itself {#self-update}

Status:  settled 2026-12-20
Decides: self-update

The holder's rule for every Android app (the `android-build` skill), after
snurra's: `make android-update` builds an app that looks for a newer one at
`http://vibes.se/bbq-predictor/update/`, fetches it where the network is not
metered, and puts up a notice whose tap opens Android's installer.

- **No other build has a trace of it.** The classes lie in
  `android-update/`, outside `android/`; `tool/update_source.py` copies them
  into a copy of the package source and adds their manifest parts. `Updater`
  is a ContentProvider, which Android starts with the app's process, so
  nothing in the program names it. Play forbids an app that updates itself.
- **It looks a minute after the app starts, and every six hours by a job of
  its own.** The siblings wait six hours in a thread; nobody keeps a weather
  app open that long. Like the fetch's, the job is gone after a restart of
  the phone until the widget or the person starts the app (sec 17.10).
  Where the server did not answer it is asked again after 15 minutes: Android
  16 cuts the network of an app that has left the screen, and one opened for
  less than a minute failed its first look (beerssh, 2026-12-21).
- **What is offered is believed only where it is signed** by the publishing
  key, whose public half the app carries (`android-update/publish.pub`).
  Then the APK fetched is read, and deleted unless it is this package, the
  version said, newer, and signed as the installed app is. Plain http is
  enough for that: who sits on the path can withhold an update and no more.
- **Two keys, made once, outside every tree** in `~/.android-keys`: `make
  android-release-key` and `make android-publish-key`. The publishing key
  has no passphrase (holder, 2026-12-21): a step of theirs in each release
  would defeat the updater, and what the key guards against, the server and
  the network, never has it. With the release key there, every
  build is signed with it and is a release one; `tool/update_out.py` refuses
  an app that can be debugged, which Android lets go back to an older
  version. Every APK before 0.82-003 was such a one under this account's
  debug key. The updates carry that key's signed word for the new one
  (`~/.android-keys/bbq-predictor.lineage`, by `android-carry-key`), so they
  install over it with its data, and each has to: Android names the oldest
  certificate to the updater, which would delete one without.
- **The Play bundle is signed with the same key**, so that Play's copy
  installs over this one. `make android-aab` used qmake's own target, which
  took neither the keystore it had asked for nor `legacyPackaging`, without
  which there is no TLS (sec 11.6); it deploys as the APK does now and ends
  with `android-play-check`.

`make check-update`, in `check`, has the app's own `UpdateOffer.java` read
what `tool/update_out.py` writes, and ten wrong offers.

Seen 2026-12-20 on an API 36 emulator, with keys made for the test: 0.81-001
fetched an 0.81-002 signed by another key and deleted it, saying so; the
right one was told of in a notice after Android had asked about notices, its
tap opened the installer, and after Update the app was 0.81-002 with its
first install date and the notice gone.

0.82-003 for arm64-v8a was the first offered, 2026-12-21, by
`make android-update ANDROID_ABI=arm64-v8a` and then `android-publish
bbq-predictor build-android-update android-update/publish.pub`. The same day
0.82-004 for x86_64, on that emulator and with the real keys, found 0.83 by
itself, and after its notice and Update was 0.83 with its station kept.
So was 0.81 with the debug key, by way of 0.82-004. **The installer is
opened afresh each time**: left at "App installed" by somebody who pressed
neither Done nor Open, it came back with that at the next update's notice,
and nothing was installed.

### 11.21 The phone's font size {#text-size}

Status:  settled 2026-12-21
Decides: text-size

Android's *Font size* is for whoever cannot read the usual one, and Qt does
not follow it. qtkit's `qtkit_follow_text_size()` does, put on by
`qtkit_start()`, at the start and as the program comes back to the front.

**Qt does take the size once.** It reads Android's fonts at the first start
on a screen of a given density, the phone's scale in them, and keeps them
in `style.json`, which does not say the scale. qtkit's
`qtkit_follow_text_size()` scales them again: a fresh install on a phone at
2.0 came up at four times the size (emulator, 2026-12-21), while one
installed over an older copy looked right. So the scale of that first start
was kept beside the file, one for light and one for dark, and only the
difference applied, by `src/ui/text_size.cpp`. Reported to qtkit, which
holds Qt's own font against the size Android's theme wrote from
2026-12-23; with both, a program installed at 2.0 came out at half size,
so ours went with the bump to qtkit 8668e03 (2026-12-24).

**The graph had to be made for it.** Every label row in it was 14 pixels,
the gutters fixed and the space under the plot 30, which at twice the size
cut each label in half. A row is now the font's height less the line's own
space, and the gutters and the space below are measured; at the usual sizes
the picture is the same to the pixel, in both layouts (compared with
0.82-003). The controls' second column takes what the first leaves, where
the fields' own least widths ran past the screen's edge.

**The two lines between the graph and the controls** had the height of
fewer lines than they wrap to (2026-12-24, hull API 36 at 2.0): a size
policy set after the wrap dropped the label's height-for-width flag, which
QLabel sets again only as its text changes. The policy keeps it now, and
`text_twice_the_size_is_cut_nowhere` has a finger present, as on a phone,
whose taller controls are what left the line short: 76 of 114 pixels.

**The *Grilling...* dialog** was wider and taller than the screen, its OK past
the edge. A field goes under its label where both do not fit, and the fields
scroll between the text and the buttons.

The same goes for a large font on a desktop. Seen at 1.0, 1.3 and 2.0 on an
API 36 emulator, and at 18 points off screen.

**The keyboard's Enter says what it does**: Search in *Find...* and Go in
the station field. Qt offers Next wherever a widget is below the field, so
Enter went to a button and looked for nothing.

## 12. The history is permanent, the forecasts are not

Everything before this section was an applet with no memory. Each refresh
replaced the bands in place, closing the window discarded them, and the
graph could only ever show the window the layout gave it.

**Observations are now kept forever. Forecasts are kept only long enough
to be checked against them, and are then thrown away.** That is the whole
rule, and it is what keeps a permanent store bounded: the only thing that
grows without limit is the record of what actually happened, which is
also the only part that cannot be re-fetched.

### 12.1 What is kept, what is discarded

**Kept forever**: every measurement. The `observed` band's station rows
and the `current` band's instantaneous readings are both measurements of
the real world, so both are archived. A station reporting every five
minutes produces about 105,000 rows a year.

**Measured rather than estimated (sec 16.76): that is 9.0 MB, about 90
bytes a row including the primary-key index, so a decade is roughly 90
MB.** The sentence here said "a few megabytes" until somebody inserted
105,000 rows and looked. It is still a file a desktop will not notice
and still bounded, which is what the rule is for -- but a phone is the
other half of this program's life, and 90 MB there is a number worth
having been told rather than discovered.

**Kept until checked**: forecast samples, in a pending queue. A forecast
sample is held until the observation for the time it predicted arrives,
at which point it contributes one error to the statistics and the row is
deleted.

**Kept forever, but tiny**: the accumulated statistics. Sums and counts
rather than the samples they came from, so the table has a fixed size
however many years pass.

**Never stored**: the raw provider responses. They are a fetch away and
they are somebody else's format.

### 12.2 Why not a standard interchange format

Asked directly, and worth recording because the answer is not "there
isn't one" -- there are several, and none of them wants to be appended
to every five minutes.

- **CF-conventions NetCDF**, `featureType = timeSeries`, is the genuine
  meteorological standard for station series and is read by xarray, R
  and Panoply. It is built for write-once archives, has no Qt binding,
  and this machine carries only the runtime library with no headers.
- **WMO BUFR** is the observation *exchange* format: table-driven,
  designed for transmission between weather services, and nobody keeps a
  personal archive in it.
- **GRIB** is gridded model output. A point time series is the wrong
  shape for it entirely.
- **Parquet** is the modern analytics standard and compresses beautifully,
  but appending one row at a time is precisely what columnar storage is
  bad at, and it is not installed here.

**SQLite is a container rather than a rival to any of those.** It gives
indexed range queries -- the thing that makes scrolling back through a
year cheap -- crash safety, and correct behaviour when two copies of the
applet are open, which happens on this machine. Measured before
choosing: `Qt6Sql` and the `libqsqlite.so` driver are both already
installed, so it costs a line in the `.pro`, a packaging dependency and
one more module in the Android kit, and no new package here.

Exporting to CF-NetCDF or to CSV stays possible and is where
interoperability actually matters. **Being handed a standard file is
worth a great deal; being unable to append a row cheaply is worth
nothing.**

Settings stay in the INI file. The store is for measurements, not
preferences, and sec 2.6.6's reasoning about a config file being
something a person can open is unchanged.

### 12.3 Verification uses the field's own vocabulary

The request was for a "forecast deviation factor". That quantity already
has a name, and several relatives worth having beside it:

- **ME, the mean error, or bias** -- the signed mean of forecast minus
  observed. This is the deviation factor, and correcting a forecast with
  it is long-established practice under the name **MOS**.
- **MAE** and **RMSE** -- the unsigned magnitude of the error. These are
  not decoration. **Bias can sit at zero while a forecast is wildly wrong
  in both directions**, so a store that recorded only bias would report a
  useless forecast as a perfect one.
- **Lead time** stratifies all of them. A one-hour prediction and a
  ten-day prediction are not the same claim, and averaging them together
  produces a number that describes neither.

Adopting the standard names costs nothing and makes the output mean
something to anybody who knows the field.

### 12.4 Rain chance needs a different instrument

**A forecast of "40% chance" is not wrong when it stays dry**, so mean
error cannot score it. The standard tool is the **Brier score** with a
reliability curve: of all the occasions the forecast said 40%, did it
rain on roughly 40% of them?

That is a different accumulation -- probability bins against observed
occurrence, not a running sum of differences -- so it is a second table
rather than another column in the first. Rain is taken to have occurred
when the observed rate exceeds 0.1 mm/h, which is a threshold and is
labelled as one.

### 12.5 The correction is a band, not an edit

Once a bias is known the forecast could simply be adjusted, and it is
not. **The corrected curve is drawn as its own band**, in its own
colour, with its own entry in the provenance ribbon.

The reason is sec 3.4 and sec 3.11.3, which this project has held to
everywhere else: the graph shows what a provider reported, and a number
nobody reported does not get to look like one that was. A correction is
this program's opinion about somebody else's forecast. It can be drawn,
and it must say that is what it is.

It applies only where there is enough evidence to justify it -- a
handful of comparisons is noise, not a bias -- so a minimum sample count
gates it, and below that the band is simply absent rather than
uncorrected-but-drawn.

### 12.6 The give-up rule

A pending forecast whose valid time has passed without an observation
ever arriving must expire, or every outage leaks rows for ever. It is
deleted once its valid time is far enough in the past that no
observation is coming.

The queue is bounded a second way, deliberately. The same valid time is
re-forecast on every refresh, and keeping all of them would store the
same hour hundreds of times. **One forecast is kept per band, per valid
time, per lead-time bucket** -- the first seen in that bucket -- which is
exactly one verification sample per bucket and turns an unbounded queue
into a few thousand rows.

### 12.7 Three numbers the implementation forced

None of these was in the design and all three had to be decided to make
it work. Recorded because each is a threshold, and a threshold nobody
wrote down gets treated as a law later.

- **The bands do not share a clock.** An hourly forecast lands on the
  hour; the station reports whenever it feels like it. Demanding an
  exact match between a forecast's valid time and an observation would
  verify almost nothing, so they pair within 150 seconds -- about half
  the station's cadence, which is the widest that cannot reach the wrong
  sample.
- **Rain is taken to have occurred above 0.1 mm/h.** The Brier score
  needs a yes-or-no outcome and the world supplies a rate, so something
  has to draw the line. This is that line and nothing else depends on it.
- **A forecast is given up on 36 hours after its valid time.** Long
  enough that a station down overnight still gets verified when it comes
  back, short enough that the queue does not carry an outage for ever.

The database runs in WAL mode with `synchronous = NORMAL`. Two copies of
the applet open at once is a real case on this machine and the default
journal makes one block the other; the risk accepted in exchange is that
a crash can lose the last transaction, which is five minutes of weather
that gets re-fetched anyway.

### 12.8 The observed band is served from the store, not from the fetch

The obvious wiring keeps the fetched band in memory and reaches for the
database only when somebody pans past it. That makes history a special
case, and special cases are where the disagreements live -- two paths to
the same band, and a seam at the edge of the fetched window where they
meet.

**So the fetch's only job is to keep the store current, and the composite
always reads its observed band back out.** Panning into last March is the
same operation as looking at this afternoon, and there is no seam because
there is no second path.

Three consequences worth stating:

- **The `current` band is NOT archived**, and that is correctness rather
  than an oversight. A current reading carries the declared validity of
  sec 3.9, and storing it with that span would put a band of priority
  300 across minutes nobody measured, overruling the forecasts sec 3.3
  ranks above it exactly so its extension stays harmless. Nothing is
  lost: the station's own history reports the same reading on the next
  observed fetch, with an honest duration.
- **A store read is stamped with when the band was FETCHED**, not when it
  was read back. Reading from disk is not freshness, and a store read
  that stamped itself as new would make sec 2.4's staleness check report
  a dead feed as healthy every time the view moved.
- **Reloading is skipped when the view is already inside what is
  loaded**, and a margin of one span either side is taken when it is not.
  The view emits on every mouse move of a drag, so this has to be cheap
  when the answer is already in memory -- **and has to SAY so, which is
  the half this originally left out**. Being cheap saved the query and
  nothing else: the caller went on rebuilding the graph's composite from
  the feed regardless, which threw away a cache costing 28 ms to refill
  and made the drag eight frames a second on a phone (sec 16.115). It
  returns whether anything was read now.

Verification runs when a round settles rather than on a timer of its own:
a round is precisely when new observations have arrived, so it is the
only moment anything new can be checkable.

`--history` reports what is actually in there -- row counts, the earliest
observation, how many forecasts are waiting, and the error table by band
and lead time. Measured on the first live run: two observations, because
that is all the station published today, and 775 forecasts queued.
**Nothing verified yet, which is right**: every queued forecast is still
in the future.

### 12.9 What building it changed

Three things the design got wrong, all found in the first hour of the
band existing and none of them predictable from the paper version.

**The ribbon is the wrong place for it, and sec 12.5 said to put it
there.** The ribbon answers "which band produced this stretch of the
drawn data". A corrected curve is not produced by a band; it is this
program's adjustment of one. Putting it there would make one strip
answer two different questions. It is drawn as a dashed overlay in a
colour deliberately outside Weather Underground's measured set -- it is
not their data, and a curve wearing their palette would say it was --
and it is labelled where it starts, because an unexplained second line
on a weather graph is worse than no second line.

**A bucketed bias drew a staircase, twice, for two different reasons.**
The first was the bucketing itself: bias is stored per lead bucket, so
subtracting it directly steps at every bucket edge and gives the line
structure that came from the schema rather than from the weather. It is
interpolated between bucket centres now, held flat beyond the buckets
that have evidence.

That fixed less than it looked like it should, because the second cause
was different and larger: **a forecast sample holds one temperature
across its whole span** (sec 3.1), so sampling the composite every
quarter hour repeats an hourly value four times. The red line is smooth
because the graph joins sample STARTS. The correction has to be built on
the same starts or it disagrees with the curve it is drawn against, in a
way that looks like data. One corrected point per underlying forecast
sample.

**The two lines have to get identical treatment.** The forecast is
rounded by the smoothing setting and the overlay was not, so the gap
between them was part bias and part smoothing -- and the entire purpose
of drawing them together is that the gap IS the correction. Anything
applied to one is applied to the other.

A fourth was found by the test rather than by looking, which is the one
worth keeping in mind: the interpolation clamped at its upper end and
not its lower, so any lead shorter than the first bucket's centre ran
the line backwards off the end of the evidence and produced a bias of
the wrong sign. **A correction that made the forecast worse, at the one
lead time where it is most nearly right.** At those leads the error is a
fraction of a degree and the rendered curve looked entirely reasonable.

### 12.10 Rain is corrected too, and independently

The first version corrected temperature alone, which was short of what
was asked for: a deviation factor for the real values, not for one of
them. Rain rate is corrected now as well, and **the two are independent**
-- a provider can be reliably warm and perfectly good about rain, so one
number covering both would describe neither. Either may be drawn without
the other, and a quantity with no evidence behind it is absent rather
than corrected by zero, which would draw a line claiming the raw
forecast had been checked and found right.

**Wind is corrected too, and drawn, because a correction nothing draws
is a correction nobody can check.** It matters here through the grilling
score (sec 7) rather than through the graph, so it is offered rather
than imposed: a checkbox, off by default, because the plot already
carries three quantities and a fourth line by default would cost every
reader something to gain what only some of them want.

It gets **its own axis**, labelled in the right gutter, rather than
being hung off the temperature or rain scale. That is the same objection
sec 3 records against putting a percentage on an existing axis: a scale
meaning two things means neither. It is drawn thin and dotted and in a
muted colour, under everything else, because it is context rather than a
headline. Corrected wind is floored at zero for the reason rain is.

Three things this turned up:

- **A corrected rain rate is floored at zero.** A band over-forecasting
  by more than it forecast would otherwise produce negative rainfall and
  the graph would draw rain below its baseline. The same clamp sec
  3.11.2 puts on the drawn curve, for the same reason.
- **And the rain BIAS is floored at zero, so the correction can only
  ever take rain away** (sec 16.97, decided by the copyright holder
  2026-09-10). The clamp above guards the direction the correction goes
  negative and does nothing in the direction it goes up, so a band that
  had been UNDER-forecasting had its dry hours made wet -- every hour of
  them, past two days out. What is given up is the genuinely-too-dry
  band, which stays too dry; what is bought is that a dry hour is never
  made wet, and a dry hour is the answer about ninety-nine times in a
  hundred here. The asymmetry is deliberate and is not a clamp for
  tidiness.
- **A rain overlay with no rain in it is not drawn.** On a dry forecast
  the raw rate is zero, a positive bias corrects it below zero, and the
  clamp puts it back at zero -- an honest dashed line lying flat along
  the baseline for the width of the graph, saying nothing. A line that
  says nothing still has to be read before it can be dismissed.
- **The overlay counts towards the scales.** It did not, and a
  correction large enough to leave the axis range ran off the top of the
  plot and was clipped at the widget edge -- a curve that simply stops,
  which reads as a rendering fault rather than as a value out of range.

And one defect, found by the test rather than by looking: an early guard
still required a temperature, left over from when temperature was the
only quantity corrected. **A sample carrying rain and no temperature was
dropped entirely**, so rain could never be corrected on its own. It was
invisible in every rendering, because the bands that carry rain here
carry temperature as well.

### 12.11 Reading the chance score, and archiving the diagnostic

**The reliability table was write-only.** It accumulated on every check
and nothing ever read it, which is a store growing a column nobody can
see -- and the argument for keeping it was that a percentage forecast
needs a different instrument. An instrument nobody reads is not one.

`--history` reports it now, and reports it against its reference. **A
raw Brier score means nothing on its own**: 0.1 is excellent in a dry
climate and poor in a changeable one. So the baseline printed beside it
is the score a forecaster earns by ignoring the weather entirely and
always predicting the observed base rate, and the skill is how much
better than that this band managed -- zero being no better than knowing
nothing. Always saying fifty percent where it rains half the time scores
0.25 and a skill of exactly zero, which is the case the test pins.

Under each score is the reliability curve, which asks the only question
a percentage can be held to: **of all the times this band said forty
percent, how often did it rain?** A calibrated forecaster's bins sit on
the diagonal.

**`--fetch-once` archives what it fetches.** It reaches the real
providers through the real feed and produces genuine observations, and
discarding them because the caller happened to be a diagnostic would put
a hole in a record whose entire value is that it has none. It honours
`--history-path` like everything else, so a check that should not touch
the archive still need not.

### 12.12 The forecast's record, beside the verdict it produced

The verification tables (sec 12.3) were collected to answer one
question -- how much should this forecast be trusted -- and answered it
only to `--history`. The verdict line carries it now:

    Best window: Thu 13:00 to 22:00 (9.0 h, score 0.76)
    record: hourly @12h  bias +1.2 C, MAE 1.7, rain skill 0.34 (n=50)

**The band and the lead are taken from the window itself**, not chosen.
A record for some other band at some other lead would be a true number
about the wrong thing.

Two details carry meaning rather than decoration. The bias keeps its
SIGN, because a band that runs warm and one that runs cold are different
problems and "1.2" says neither. And rain is reported as skill rather
than as a raw Brier score, because 0.1 is excellent in a dry climate and
poor in a changeable one -- only the comparison against always
predicting the base rate says which this is.

Where nothing has been checked yet it says so, rather than leaving the
space blank. An absence reads as "nothing to report"; the truth is that
nothing has been scored yet, which is a different thing and the normal
state of a fresh install.

### 12.13 The archive has no today in it

*The cause was a cache and not the endpoint: sec 2.6.5.2, 2026-12-20. Today
is asked for elsewhere now; yesterday's fetch stays.*

`record: none yet` on the verdict line, on two phones, for days. The
store said why:

    forecast_pending   1634 rows
    observation           6 rows
    verification          1 row
    reliability           0 rows

Six observations across three days, and their times give it away --
two per day, always the first eleven minutes of the LOCAL day:

    08-11 22:04Z, 22:09Z
    08-12 22:04Z, 22:09Z
    08-13 22:04Z, 22:09Z

The observed band asks `/v2/pws/history/all?date=<today>`, and **that
endpoint is an archive: today is not in it yet.** Whatever the hour, it
answers with the first couple of rows of the day and nothing since.
Every ten-minute refresh got the same two rows, the primary key on
(station, valid_utc) deduplicated them, and the archive grew by two a
day.

Measured against the same station on the same afternoon, changing only
the date:

    date=today       2 samples, 00:04..00:15 local
    date=yesterday   288 samples, a full day at five minutes

288 is the figure the client's own comment promises of this endpoint.
Nothing was wrong with the station, the parser, or the store.

**Verification is a whole section of this document and it could never
have worked.** A forecast is scored by matching it against an
observation at the same instant; with two observations a day there was
nothing to match. The queue was not the problem -- 1634 forecasts were
waiting patiently for measurements that were never going to arrive.

Yesterday is fetched separately now, on a six-hour interval since it
cannot change, and from the startup path as well as the heartbeat: the
heartbeat refuses to run while anything is outstanding, a launch has
everything outstanding, and a phone that is opened and backgrounded may
never reach an idle beat at all. The same product and handler serve
both days, because the reply is archived and the series is then rebuilt
from the STORE rather than from the reply -- so two days accumulate
instead of replacing one another.

One launch now archives 290 observations where it archived 2.

**The lesson is about silence.** Nothing failed. Every band reported
success, `missing` said `none`, the fetch log looked healthy, and the
one line that could have said otherwise -- `record: none yet` -- reads
exactly like a feature waiting for enough data. A pipeline starved at
its source looks identical to one that is merely young.

#### 12.13.1 A finished day that comes back short now says so

Sec 2.6.5.1 cost an archive and several hours, and what made it
expensive was not the cache: it was that **a short answer is not an
error**. 78 observations arrived where the day held 288, every band
answered, every status was 200, and 78 rows parse exactly as well as
288. The only evidence was a store that quietly stopped growing, which
is the least legible symptom this project has.

The backfill asks for a day that has ENDED, so its answer can be checked
against the question. Whatever the station's cadence, a finished day
should be answered with observations reaching its end; three hours short
is called a hole and said out loud.

**On time rather than on count**, which is the part worth keeping. A
station reporting every fifteen minutes gives 96 rows a day and one
reporting every five gives 288 -- both normal, so a threshold on rows
would have to know which station it was looking at, and would be wrong
for the next one. The clock needs no such knowledge.

It reports through `band_failed`, which puts it on the status line --
the instrument that finally diagnosed sec 2.6.5.1 after logcat had been
read twice. The day is cleared when it is checked, so one request cannot
complain twice.

**Written after the fact, which is the honest order to record.** The
defect it guards was found by hand, and this only ensures the next one
announces itself rather than waiting to be noticed.

#### 12.13.2 The store's own failures were invisible

A sweep for the shape sec 2.6.5.1 and sec 3.21 both had -- something
that answers successfully while doing less than it should -- found two
in the store layer, and they compound.

**Every caller discarded the count.** `record_observations` returns how
many rows it wrote, and all five call sites threw it away. **And
`last_error` is read only at open.** Every failed statement sets it and
nothing looks again, so a write that lost half a day looked exactly like
one that lost nothing: the fetch succeeded, the band was drawn, and the
rows were simply not there. That is the same silence the stale cache
hid behind, one layer lower and permanently armed.

Observations are the case where the two numbers MUST agree: every sample
is an upsert keyed on its own timestamp, so nothing legitimately
collapses. They are compared now, and a disagreement goes to the status
line carrying the store's own words.

**Forecasts are deliberately excluded**, and that distinction is the
whole reason this is a guard rather than an assertion. They are kept one
per band, per valid time, per lead bucket -- so fewer stored than given
is the ordinary case there, and a check that treated it as a fault would
cry on every fetch until somebody switched it off.

**An empty store is excluded too.** Sec 12 makes the archive optional --
a feed whose store will not open still draws -- so a program that has
not been given one must not complain about it on every response. The
test asserts that case first, because a guard that fires when nothing is
wrong gets removed, and then the real one goes with it.

#### 12.13.3 A quiet station reads as healthy

Measured 2026-09-04, hours after a second station was pinned:

    ISTOCK877   WU holds 49 rows, newest 02:04 UTC
    ISUNDB5     WU holds 64 rows, newest 03:19 UTC
    clock                                03:22 UTC

The watched station had stopped publishing 78 minutes earlier and its
neighbour had not. **Nothing in the program said so.** Sec 2.4's
staleness check answers "when did we last FETCH", and the fetches were
succeeding perfectly -- returning the same rows every time, which is
exactly what a faithfully-fetched dead station looks like.

So the still-running day is checked for a different thing from the
finished one. A day in progress cannot be short, because it has not
finished; what it can be is stale, and its newest observation falling
more than forty-five minutes behind the clock now names the station on
the status line. Forty-five is well clear of the three minutes a healthy
station runs behind, and well inside the seventy-eight that went
unremarked.

**The two checks share a function and must not share a judgement**, and
the test asserts that directly. Yesterday's newest observation is a day
old by definition, so a backfill judged as a running day would call
every station quiet on every backfill; a running day judged as a
finished one would call every afternoon a hole. One fixture for each,
and one assertion that the backfill draws the hole message rather than
the quiet one.

**It also changed an older test, which is worth recording rather than
patching over.** `check_day_is_whole` clears the day when it uses it, so
a second call is now read as today's fetch -- and the truncated-day
fixture's rows are long past, so it draws the quiet complaint. That is
the correct reading of a response carrying nothing recent. The older
test counted complaints; it counts HOLE complaints now, because the
count stopped meaning what it did when the function learned a second
question.

**This is the second time tonight the pinned station has paid for
itself.** It filled the archive when the key fetch was refused, and it
is what makes this finding legible: one station going quiet is
ambiguous, two disagreeing is not.

#### 12.13.4 A missing day is asked for {#missing-days}

Status:  settled 2026-12-20
Decides: missing-days

Only yesterday was ever asked for, so a day nothing ran on was lost for good:
of the 62 days between the first and last observation of ISTOCK877 on this
machine, 52 were absent and 2 cut short. The cache of sec 2.6.5.2 added to
them. Weather Underground has the days: 288 rows for each asked of on
2026-12-20, back to a year before, and in tenths.

So once in ten minutes the newest day that is missing, or ends three hours
early, is asked for and archived: the watched station's, then the pinned
ones'. The publisher does the same for each station it fetches, which is how
an applet that reads a server has its history mended, as the months it
fetches change. It goes back to the first observation held and no
further, at most a year: what is watched gets no gaps, and a station new to
the program does not cost 366 requests.

**A day that was answered is kept in the archive as asked for**
(`filled/<station>`), whatever came, since a station that was down has
nothing to send. A request that failed is not an answer and is made again.
None of it reaches the status line.

**A whole day in whole degrees is asked for again, once** (2026-12-21). Every
day archived until tenths were asked for (sec 2.6.5.2) is one, and the
provider has it in tenths: at least 48 readings and no fraction among them.
The rows are replaced where they stand, and a whole number never replaces
the tenths it is the rounding of, or the next copy of a server's month would
undo it. No score changes, since a forecast is
scored once.

#### 12.13.5 And the days the graph is dragged to {#view-days}

Status:  settled 2026-12-21
Decides: view-days

The graph can be dragged into the past, and for a station chosen this week
there was none: missing days are looked for from the first observation held
on, and Weather Underground's year before that was never asked for. Once the
view has been still for half a second, the days in it that are missing are
asked for, newest first, one at a time while they are in view, and each is
drawn as it comes.

- **Somebody looked there, so it costs what they looked at**: nothing where
  the view shows more than 15 days, which zooming out to a year would make a
  request for each of, and nothing beyond a year back.
- **From Weather Underground also for a station vibes.se serves.** The
  server's history begins where it first heard of the station, so it is no
  answer to the days before; the rest is still the server's (sec 15.12).
- The days between are then filled as any others are (above), so the
  station's history has no hole in it.

Seen 2026-12-21 on scratch archives: three days of ILUND86 before the
server's first, of ITYRESTY3 40 days back and of KNYNEWYO1552 200 days back,
216 to 288 readings each, drawn as they came.

### 12.14 A sensor that never moves is not a measurement

With observations finally arriving (sec 12.13), the first real
verification came out as this, against the station this project was
written for:

    hourly  temperature  bucket 4  n=12  bias -6.67  MAE 6.67

Bias equal to MAE means every error had the same sign, which is a
signature rather than a result. The archive said why: 292 observations,
temperature 22.0 in every one of them. Asking Weather Underground for
the raw day confirmed it is not a parsing fault -- the API returns

    tempAvg = tempHigh = tempLow = 22
    dewptAvg = 22
    humidityAvg = 99
    windspeedAvg = 0..7        <- moving normally
    qcStatus = 0

for all 288 rows. Temperature equal to dew point at 99% humidity, held
for a day while wind and pressure vary, is a soaked or enclosed probe.
`metric.tempAvg` is the correct field; the data behind it is not a
measurement.

**The consequence is not confined to a table.** The corrected band
(sec 12.5) is drawn from these numbers, so a stuck probe becomes a
curve on the graph carrying the authority of a measurement. -6.67 C is
not a forecast error; it is the distance between the weather and a
broken sensor, and it was about to be subtracted from the forecast.

So a quantity whose observations never change across six hours and
twenty-four samples is not scored, and the refusal says so out loud:

    temperature at ISTOCK822 never changed across 23 hours of 288
    observations; not scoring it

**Per quantity, not per station.** The same station's wind moves and is
worth scoring -- its +8.2 km/h bias is a real systematic error, a
sheltered garden reading lower than a regional forecast, and exactly
what the correction exists to remove. Refusing the whole station would
throw that away with the bad field.

The thresholds are deliberately conservative. An hour of unchanging
temperature is ordinary weather, particularly at the whole-degree
quantisation this source reports; six hours of it, across a sunrise or
a sunset, is a fault. The test is exact equality rather than a
tolerance, because what it catches is a repeated number, and a
tolerance would begin refusing calm days.

**This does not fix the station.** It stops the program stating a
confident number about a forecast on the strength of a probe that is
not reporting the weather. Choosing a better station is the other half,
and it is not the program's to choose.

### 12.15 The seeding refusal is tested by running the program

`--seed-verification` writes invented statistics, and it must never
write them into the real archive. The guard is four lines in `main()`:
no `--history-path`, no seeding.

Nothing checked it, and it is precisely the kind that stops working
without anyone noticing. **It produces no output when it is doing its
job, and what it prevents is silent too** -- fabricated bias rows
sitting in the store looking like measurements, feeding the corrected
band onto the graph. The APK signature check in this project stopped
matching when a tool changed its output format and reported nothing
wrong for months (sec 11.4); this is the same shape in a place where
the damage is to data rather than to a build.

It cannot be tested by linking, because it lives in `main()` and a test
binary cannot have a second one. So `test_seed` runs the built program.

**Both directions, and the second is not garnish.** One case asserts
the refusal without `--history-path`; the other asserts that seeding a
scratch file DOES work. Without the second, the first would pass just
as loudly if the binary were missing, broken, or refusing everything --
which is exactly the failure the suite hit while being written, and
which the refusal test alone reported as success.

The check is on the filesystem as well as the exit code. Every standard
location is redirected into a temporary directory, and the test asserts
that no `.sqlite` appears anywhere beneath it. A program that refused
politely and wrote the rows anyway would pass an exit-code assertion.

Two things this cost, both worth knowing:

- **`make test` now builds the application.** The suite exercises the
  program, so it depends on it. Tests are still not built by the
  default target; the dependency runs the other way.
- **The path must be absolute.** `ARTIFACT` is a bare name for an
  in-place build, `QFile::exists` resolved it against the working
  directory and `QProcess::start` searched `PATH`, so the child never
  launched -- and the run took two milliseconds while reporting a
  failure about missing output rather than about a missing program. A
  test that cannot start its subject should say so in those words.

### 12.16 Why nothing has scored, measured rather than explained

Verification is still empty, and the reason has been guessed at twice in
this project's life. It is now measured, against the desktop's real
archive, and it is two ordinary things rather than a fault:

    due forecasts                     226
    due with an observation to match    0

    ISTOCK822    6 observations, ending 2026-08-13
                 163 due forecasts from 2026-08-26
                 nearest observation to any of them: 12.5 days

    ISTOCK877    542 observations, ending 2026-08-27 19:09
                 63 due forecasts, the earliest at 21:10

ISTOCK822 is the dead station of sec 12.13 -- its queue is orphaned and
will expire rather than score, which is expire() doing its job.
ISTOCK877's due forecasts are all LATER than its last observation,
because WU's history endpoint lags its current endpoint by about two
hours and the machine has not fetched since. Both resolve themselves;
neither is a defect.

**But the question that produced this was worth asking**, and the answer
was not obvious: a forecast falls on an hour boundary and a station
reports on its own cadence, so the two timestamps are never equal, and
the whole feature rests on the match window being wide enough. A first
query using exact equality returned zero and looked like proof the
pairing could never work.

Measured on ISTOCK877's real observations: of the 45 hour boundaries
inside two days of data, **all 45 have an observation within 150
seconds, worst case 63**. The window is comfortable rather than
marginal, which is the number nobody had.

**The suite could not have told us that.** Every verification test here
places observations at exactly the instants the forecasts are valid for
-- a fixture that agrees with the code by construction, proving the
arithmetic and saying nothing about whether real data pairs at all. So
one test now uses a station's own clock: 299-second spacing from an
offset that is not a factor of an hour, with an assertion that no
observation coincides with a forecast time, so a later edit cannot
quietly turn it back into the aligned test it exists to complement.
Narrowing the window to 30 seconds makes it fail.

#### 12.16.1 The sweep, watched working on the real archive

The desktop store sat untouched from 2026-08-28 to 2026-09-04 -- every
run in between passed `--history-path` at a seeded scratch file, so the
real one was frozen rather than broken. Its 916 stale rows for a dead
station read as an expiry defect at first glance, and were not: nothing
had run against that store. A probe pointed at the wrong file says
whatever the wrong file happens to hold.

One real round then produced the clearest evidence yet for sec 14.5:

    ISTOCK822    916 -> 478   438 orphaned rows expired
    ISTOCK877    749 -> 1189  new forecasts queued
    verification   0 -> 6     the desktop scores for the first time

**ISTOCK822 is not the watched station in that run.** Under the rule
sec 14.5 replaced, its queue could never be scored and never be expired,
because both ran for `m_station_id` alone -- so those 438 rows would
have sat there for ever. The queue-driven sweep is what reaches them.

The 478 that remain are correct rather than missed: they were recorded
on 26 August against a fifteen-day horizon, so their valid times run to
about 10 September and most are still ahead of the 36-hour give-up
window.

### 12.17 One question found most of these, and it is worth keeping

Eight defects were found in a single pass, and they are one family
rather than eight. None of them made anything fail: every one was work
that did not run, or ran for a reason other than the intended one, on a
path where the common case looked right.

    14.5   scoring ran for the watched station only
    14.6   `verified` was emitted to nobody
    14.8   the old station's bands outlived the station
    14.8.1 fixing one band left the fault in five others
    14.8.3 the fix was correct and the graph never saw it
    14.9   freshness kept per product, asked per station
    14.11  a warm bias printed without its sign
    3.19.1 the wind was painted over the line it is context for

**The question that produced them is not "is this correct".** It is
**"what else was keyed on the assumption that just changed"** -- and it
has to be asked after each fix rather than once at the start, because
each answer moves the assumption again. Scoring keyed to the watched
station led to bands keyed the same way, which led to freshness, which
led to the graph's copy of the bands; folding the rain chance into the
plot led to the wind painted above it.

Three shapes recur inside that, and they are what to look for first:

- **A consumer that is right by coincidence.** A cold bias printed
  correctly because the minus comes from the number; the graph usually
  showed the new station because a fetch usually succeeds. Every extra
  passing case raises confidence in the wrong mechanism.
- **An order that was safe while the parts were apart.** Both paint-order
  faults were correct while each series had its own panel, and neither
  changed when the panels merged.
- **A fix nothing consumes.** Correct in the model, invisible on the
  screen, and indistinguishable from a working one by every instrument
  the project had -- which is what bought `test_window` (sec 14.10).

**The instruments that answered where reading did not**: counting
listeners for every signal, now a gate; sabotaging each fix and watching
exactly one test go red; asserting a RELATIONSHIP where a value would go
stale, such as the temperature line being pixel-identical whether or not
the wind is shown; and rendering the thing and looking at it, which is
how the tray's invisible digits, the caption on the wrong side and a
station box naming a station the program was not reading were all found.

### 12.18 The first real scores, and what they say

Verification fired between 29 August and 3 September, on the Fold, and
these are the first forecasts this project has ever scored against
measurements it collected itself. Recorded here because they existed
only in a session's context, and because the numbers are the entire
point of sec 12.

    archive on 2026-09-03
      observations   1719   2026-08-25 22:04 .. 2026-09-03 04:28
      pending        1786
      verification     34 rows
      stations         23

    temperature, mean error / mean absolute error, in C

      lead    extended (Open-Meteo)     hourly (WU)        n
      1 day       +0.96 / 1.01        +0.32 / 0.56        25
      2 days      +1.09 / 1.23        +0.30 / 1.41        27
      4 days      +0.19 / 1.36         0.00 / 1.11        54
      1 week      -0.29 / 1.35        +0.13 / 0.80        30

**Weather Underground is the better forecast here at every lead**, by
mean absolute error, and Open-Meteo runs consistently WARM -- about a
degree at one and two days. That is a systematic bias rather than
noise, and a systematic bias is exactly what the correction band of
sec 12.5 exists to remove, so the correction should be worth more on
the extended band than on the hourly one.

**Read them as provisional.** The samples are 25 to 54 pairs from nine
days of one station in one season. The two-day row is the one that does
not fit the story -- WU has the better mean error and the worse mean
absolute error, which is what a small sample with one bad hour looks
like. Nothing here justifies dropping a provider.

**Rain is not yet measurable.** The precipitation rows divide into
count-13 groups with an absolute error of 0.000 and count-22 groups
around 1.37: dry hours both providers called dry, and a handful of wet
ones neither got right. Sec 12.4 already says rain needs a different
instrument from temperature, and this is that saying it in data.

**The band numbers are a trap worth naming.** These were first read out
with `band 3` labelled `hourly`, because the enum was guessed rather
than checked -- it is `observed, current, nowcast_fine, nowcast,
extended, corrected, hourly`, so hourly is 6 and 3 is the nowcast. The
first table produced had Open-Meteo's figures under WU's name. Any
query against `verification` should take the labels from
`bbq_band_name` rather than from memory.

#### 12.18.1 A second station, pinned

`ISUNDB5` is pinned as of 2026-09-04, at the copyright holder's
instruction: 0.35 km away against `ISTOCK877`'s 2.06, reporting, and
with its history endpoint current. Chosen on evidence rather than
distance -- the current reading and the history of every nearby
candidate were checked first, and `ISUNDB6` was rejected for publishing
no temperature at all.

The reason is redundancy rather than accuracy. An archive fed by one
garden is one station away from nothing, and sec 12.16 already recorded
what a dead station costs: `ISTOCK822`'s queue was orphaned for weeks
and could only ever expire.

It was pinned by editing the store directly with the app stopped --
pulled, checkpointed, updated, pushed back, byte-verified -- because the
Pin control applies to the WATCHED station, so pinning a second one
through the interface means watching it, pinning, and switching back.
That works and is clumsy; whether the control should offer a per-station
pin is an open question rather than a defect.

#### 12.18.2 Other stations are pinned from a list

**"Pin others..." beside the Pin box** opens the known stations as a
checkable list, and OK pins or unpins what changed. Nothing else is
written: an OK over an untouched list leaves every pin as it was, and
Cancel writes nothing. The Pin box still answers for the watched station
and reflects a change made in the list. Added 2026-11-13 because the
question sec 12.18.1 left open turned out to be a UI one. The holder's
rule of 2026-11-06 settles those from prior art rather than by asking,
and nothing in this record reserved it.

**The shape followed is the checkable list in a dialog** that
Thunderbird's folder Subscribe dialog and KDE's toolbar editor use for a
flag per item. A context menu on the station drop-down's items was the
other candidate. It was rejected because a touch screen cannot reach it,
and this window is also the phone's.

`test_window`'s `a_station_not_watched_can_be_pinned` pins a station
that is not watched, checks that an untouched OK and a Cancel write
nothing, and unpins the watched one from the list. Removing the refresh
after OK left the Pin box checked and turned the test red.

### 12.19 The correction was the one claim nothing checked

Sec 12.18 scores three bands -- the nowcast, Open-Meteo's extended and
WU's hourly. It does not score a fourth, and the omission is the
interesting one: the CORRECTED band was never in the store at all.

    verification bands on the device: 3, 4, 6
    the corrected band is 5

Every band that gets scored comes from a provider. The corrected band is
the only series this project produces itself, and its whole purpose is a
claim -- that subtracting a measured bias from a forecast makes it
better. That claim was the only one in the program nothing was
measuring. It was computed for the screen, drawn, and thrown away.

**It is queued for scoring now**, on the same clock as the raw bands, so
`verify()` folds it in beside them and the archive answers the question
by itself. In a few days sec 12.18's table gains a row, and if the
correction does not help, that will be visible rather than assumed.

Two details that are decisions rather than mechanics:

- **It is recorded over the COMPOSITE's coverage, not the view's.**
  `corrected_forecast()` is normally asked for whatever is on screen,
  which is right for drawing and wrong for archiving -- what got stored
  would otherwise depend on where somebody had dragged the graph.
- **It is queued before the scoring in the same round**, so a round
  that settles leaves the raw bands and the correction waiting on the
  same observations rather than a round apart.

`pending_count` gained a per-band form for the test, because a total
cannot say WHICH band arrived -- and recording the hourly band twice
would have satisfied a bare count while measuring the thing that was
already measured.

**Confirmed on the device rather than assumed.** After one round on the
Fold the queue holds

    nowcast    154
    extended   772
    hourly     749
    CORRECTED  354

so the correction is being archived for the first time. A correct
function is not a working feature, and this is the half that says
something consumes it.

**The obvious worry is already guarded.** Once band 5 carries
verification rows of its own, the question is whether the correction
starts correcting itself -- a feedback loop where each round subtracts
the residual bias of the last. It cannot: `is_forecast()` in
`correction.cpp` returns false for `corrected`, so it is never a band
the correction reads a curve for. The switch is exhaustive over the
enum, so a band added later fails to compile rather than quietly
joining the loop.

**Queued is not scored, and the two are tested separately.** `test_feed`
proves the correction reaches the queue; that is half the claim, because
a band can sit in `forecast_pending` for ever if anything downstream
declines it -- a lead bucket computed differently, a quantity name that
does not match, the stuck-sensor guard. `test_history` therefore records
a corrected-band forecast, observes it, and requires a verification row
with the right bias. Without that pair the answer would have arrived in
three days as an ABSENCE, which is the hardest kind of result to notice.

**The test was written after the code, which is the wrong order, so it
was sabotaged before it was believed.** Returning 0 from the archiving
step -- computing the correction and discarding it, which is precisely
the old behaviour -- makes it report that the correction was not queued
at all.

### 12.20 The verdict itself was unmeasured

Sec 12.19 closed the gap for the corrected band. The same question asked
once more finds a larger one, and this is as far as this lens goes:
**nothing scores the grilling verdict.**

The store scores three quantities -- temperature, precipitation rate and
wind -- for each forecast band. The verdict is a FOURTH thing, computed
from all three by `bbq_grill_score`, and it is the sentence at the top
of the window, the thing the program is named for, and the only output
anybody acts on. It has never been compared with what happened.

The three quantities do not answer it between them. The score is a
PRODUCT of ramps, so its error is not any combination of theirs: a
forecast can be half a degree out on temperature, a hair out on rain and
still move a window's score from 0.6 to 0.2, because the rain ramp
happened to cross. "Each ingredient is roughly right" and "the
recommendation was right" are different claims, and only the first is
being made.

**It is cheap, and that is the argument for doing it.** `verify()`
already pairs a queued forecast with the observation at its valid time,
and both rows carry temperature, precipitation and wind -- so a
forecast-side score and an observed-side score can both be computed
there, from data already in hand, and folded in as a fourth quantity
beside the others. No schema change, no new fetch, and the existing
sabotage-tested machinery does the rest.

**One decision has to be made first, and it belongs to the holder.** The
score includes an HOUR factor: the small hours score low however good
the weather is (sec 7). That factor is a preference, not a forecast --
it is known perfectly in advance and cannot be got wrong -- so scoring
it would flatter every band equally and measure nothing. Leaving it out
means the quantity is "how good was the weather for grilling", which is
the honest thing to verify and is NOT quite the number on screen. The
alternative is to score the verdict exactly as displayed and accept that
a constant is being carried in it.

**Built 2026-09-04, with the hour factor left out by the holder's
choice.** The store scores a fourth quantity, `grill`, folded in beside
the three ingredients from rows `verify()` had already paired -- no
schema change, no extra fetch.

**The chance is left out too, for a reason the hour factor's argument
supplies.** A probability has no counterpart in an observation: it
either rained or it did not. Comparing a forecast tempered by confidence
against a measurement that has none would score the confidence rather
than the weather. So the quantity is temperature, rain rate and wind --
the part that can be right or wrong about the world -- and it differs
from the number on screen in exactly two named ways.

Scored only where BOTH sides carry all three fields. A score from two of
them is not comparable with one from three, and folding both into one
average would quietly mix two different measurements.

**The test is chosen so the wrong answer differs from the right one.**
The forecast is a tenth of a degree out on temperature, exact on wind,
and calls a downpour dry. The rain ramp puts the verdict almost on the
floor while the temperature record still reads as very nearly correct --
which is the finding of this section asserted rather than described. A
fixture whose verdict error merely tracked its temperature error would
pass against code that never computed a verdict at all.

The first attempt did exactly that, and was corrected rather than
accommodated: it reported a verdict error of 0.146 against a threshold
of 0.15, and the honest fix was a sharper fixture, not a lower bar.
Sabotaged afterwards by scoring three quantities instead of four, which
makes it report that the verdict was never scored.

**And it is shown, because a measurement nothing displays is the same
fault one layer up.** The record line carried temperature and rain and
would have carried the verdict nowhere -- which is exactly the shape
sec 14.6 and sec 14.11 record, arriving again in the hour the quantity
was added. It reads

    record: hourly @1h  bias +0.3 C, MAE 0.6, verdict +-0.42 (n=54)

as a tolerance rather than a signed bias: the score runs 0 to 1 and its
sign says which way a recommendation erred, which is a second question.
The hour marks took three passes to get right, and the first two moved
the wrong dial. 7 pixels at alpha 110, then 9 at 175, then 12 in a
different colour entirely -- because they were drawn in `grid`, which on
the dark palette is #33373b against a #16181a ground. Luminance 52
against 24 is invisible at any alpha and at any length, so fading and
lengthening were both adjusting something that could not have worked.
They use `axis_text` now, the colour of the labels they stand under,
with the hourly ones at 140 alpha to sit behind the labelled ones. A
mark nobody can see is not a quieter cue, it is an absent one -- the
opposite failure from the banding it replaced.
What a reader wants first is how far off the answer has been.

Tested by seeding a grill row and reading the line, because the weather
takes days to supply one -- sec 14.11 is what happens when a display
path is never exercised -- and sabotaged by measuring the verdict and
not printing it, which makes the test name the omission.

#### 12.20.1 A dry spell is not a dead gauge

The verdict shipped inert, and the device said so within the hour: no
`grill` rows appeared, while temperature and wind gained new ones.

The stuck-sensor guard of sec 12.14 fires when a quantity never moves
across enough samples and enough hours, and the verdict was vetoed if
ANY of its three ingredients was stuck. Measured on the phone: 68
observations across 23 hours, every one reading 0.0 mm/h. A dry day
trips that guard every time -- so the quantity was skipped in exactly
the weather somebody would light a fire in, which is the common case and
the one the program exists for.

**Stuck at zero is not the same as stuck.** For temperature or wind a
flat line across hours is pathological and still vetoes outright:
neither has a value meaning "nothing is happening". Rain does. A gauge
reading zero all day is indistinguishable from a dry day and is far more
often a dry day; a gauge stuck at 3 mm/h is broken whatever the sky is
doing. So a stuck rain gauge blocks the verdict only when it is stuck at
something other than zero.

**The guard's judgement on the QUANTITY is left alone.** Rain still goes
unscored during a dry spell, and the warning still prints. Changing that
would move every statistic already in the archive, and it is a separate
question from whether the verdict can be computed.

Found by looking for the row rather than waiting for it. The feature was
built, tested, sabotaged, shipped and installed, and every one of those
steps passed -- the fixtures all had rain in them. Nothing but the
device's own dry week would have shown it, and only then as an absence.

#### 12.20.2 The first verdict scores, and what unblocked them

Measured on the phone 2026-09-04, minutes after the encoding fix of sec
2.6.5.1 reached it:

    ISTOCK877   1721 -> 1978 observations, newest 22:09 -> 02:04
    temperature   14 -> 25 rows
    wind_kph      14 -> 25 rows
    grill          0 -> 23 rows

    verdict, mean absolute error on a 0..1 score

      band        lead    n    MAE
      extended     1h     10   0.120
      extended     3h     11   0.111
      extended     6h     11   0.123
      extended    12h     12   0.150
      extended     1d     10   0.176
      extended     4d     18   0.066
      extended     1w     22   0.167
      corrected    1h      1   0.065

and the record line on the device now reads

    record: hourly @4d  bias -0.1 C, MAE 1.0, rain skill 0.00,
            verdict +-0.06 (n=72)

**Read them as provisional.** Single figures per bucket, one station,
one night, and the buckets do not order sensibly yet -- four days scores
better than one hour, which is noise rather than a finding. The
`corrected` band has ONE pairing, so the question this was all built to
answer -- does removing a measured bias beat the raw forecast -- is not
answerable yet. It is being asked, which it was not that morning.

**What unblocked it was not the scoring work.** The verdict quantity,
the dry-spell fix and the display were all in place and producing
nothing, because the archive had stopped advancing: the store sat at one
observation from 00:09 local for five hours while every band answered
and every status was 200. Fixing the stale gzip variant filled 257
observations in a single round and the pairings followed immediately.

That is worth keeping as a shape. **A measurement that reports nothing
is not evidence that the measurement is broken.** Three separate things
were suspected and one of them -- the dry-spell veto of sec 12.20.1 --
was a real defect found and fixed on the way, which made the silence
look explained twice over. The actual cause was two layers below, in
what the fetch was being handed.

#### 12.20.3 Both archives score now, and what they say so far

The desktop store still carried the damage from the stale-cache period
-- 622 observations with a 17.6-hour hole. One fetch with the fixed
client repaired it: 879 observations, continuous, current to two minutes
ago, and verification from 6 rows to 44. Nothing had to be reconstructed
by hand, because `history/all` returns a whole day and the store upserts
by timestamp; the hole filled itself.

The first cross-band verdict figures, from the desktop, mean absolute
error on a 0..1 score:

      lead    extended (Open-Meteo)   hourly (WU)    n
      1h            0.242                0.050       2
      3h            0.232                0.033       3
      6h            0.210                0.000       1
      1w            0.191                0.087      17

**The verdict tracks provider quality and amplifies it.** WU's
temperature advantage in sec 12.18 was roughly a factor of two; on the
verdict it is four to seven at short leads. That is what a product of
ramps does to an error, and it is the argument sec 12.20 made in
advance -- being right about the ingredients and being right about the
recommendation are different claims, and the second is the harsher test.

**The corrected band has no rows in either archive**, and that is the
design working rather than a fault. `bbq_correction_minimum` is 20: a
bucket with fewer verified pairings produces no correction at all, so
there is nothing to queue and nothing to score. These buckets hold 1 to
23. Until a bucket clears 20 and stays there, the question this whole
chapter exists for -- does removing a measured bias beat the raw
forecast -- cannot be asked, and the absence of a row is the honest
answer rather than a missing one.

Read every figure above as provisional. Several buckets hold one or two
pairings, the leads do not order sensibly yet, and one night of one
station in one season is not a finding about either provider.

#### 12.20.4 The correction engaged, one round later than it should have

Two buckets crossed the twenty-pairing minimum and no corrected rows
appeared. The lookup was not at fault -- it clamps flat at both ends, so
a single qualifying bucket is enough to correct every lead. The order
was.

`record_corrected` ran BEFORE `verify_all` in the same round, so it read
the statistics as they stood before that round's scoring. A bucket that
crosses the minimum during `verify_all` therefore produced nothing until
the round after. Predicted from reading the code and confirmed by
running a second round: 353 corrected rows queued immediately.

**The comment justifying that order was wrong, which is how it
survived.** It said the correction was queued first so that the raw
bands and the correction would wait on the same observations. They do
either way -- the raw bands are recorded when their responses arrive,
earlier in the round, and nothing about this ordering changes what any
of them is scored against. A reason that sounds like one is worse than
none: it answers the question a reader would otherwise ask.

Scoring now runs first and the correction is built from what it
produced. The one-round lag is gone, and the comment says what the order
actually buys.

**The threshold is doing real work and should be left alone.** Twenty
pairings per bucket is why the correction stayed silent through a week
of thin data rather than confidently subtracting a bias measured from
two samples. It engaged the moment it had evidence, which is the
behaviour sec 12.5 asked for.


### 12.21 A forecast is scored once, whoever is looking

Found 2026-12-10 by asking what `--tui` makes common: two copies of the
applet on one archive, the tray's and one over ssh. `verify()` read the
queue, and then added the scores and emptied it in a transaction of its
own. Two processes that had both read it both scored it, and the sums in
`verification` are permanent. **The phone had this already**: its
background fetch is a process of its own (sec 17.7) and verifies beside
the open app.

The delete comes first now, and only the process whose delete removed
the row scores it. As the transaction's first write it waits for the
other's and then sees what that left, which a check made before it would
not. `a_forecast_another_process_scored_is_not_scored_again` holds the
write lock across the moment between the two, and scored four for none
before.

**The same change ended a second way to count twice**, a rare one. Sec
12.7 pairs a forecast with a reading within 150 seconds, "about half" a
five-minute cadence, so that it cannot match two. ISTOCK877's commonest
interval is 276 seconds, so it can: of the quarter hours the desktop
archive has its readings for, 3 in 960 have two, and none of the three
other stations' 397. Such a forecast was scored by both. The nearest
reading scores it now, and the other finds it gone.

**And a forecast is not queued inside that window**: scored up to 150
seconds early, it was no longer in the queue, and the other process's
fetch in those seconds put it back to be scored again. A moment that
near can have its reading already, so there is nothing left to predict.

**The epoch is not moved** (sec 16.120). What is stored is the same
quantity by the same rule, with some forecasts weighted twice in the past,
by two readings minutes apart; a bump would empty the record to remove a
weight, and what the applet says then is still the holder's question (sec
16.120.5). How often two processes did overlap is not recoverable.

## 13. Navigating the graph

**Drag to pan, wheel to zoom about the cursor, double-click to return to
now.** The map and charting convention, chosen because it is the one
most people already have in their hands.

The window stops being a layout constant and becomes graph state. The
layout still supplies the *initial* span (sec 10), which is what a fresh
window should open at; after that the view is the user's.

Panning away from now stops the view following the clock. A graph that
kept scrolling itself while being read would fight the reader, and
double-click is the way back rather than a mode nobody can find.

### 13.1 What "snappy" costs

Sixty frames a second is sixteen milliseconds, and a full paint measured
7.6 ms with a single day of data. That is headroom, but not much, and
three things get worse with a permanent store rather than better:

- **`bbq_series::range()` scans linearly from index 0.** With a year in
  memory that is about 10^8 operations per repaint and panning would
  crawl. It becomes a binary search, which `at()` already uses on the
  same sorted vector.
- **Only the visible window is loaded.** The store is queried by time
  range against an index; the whole history is never in memory at once,
  however much of it accumulates.
- **Zoomed out, there are more samples than pixels**, so columns
  aggregate. That is already how `reduce()` works, and the store makes it
  load-bearing rather than incidental.

### 13.1.1 The gestures are asserted, not just looked at

Every other visual question in this project was settled by rendering a
picture and looking at it, and for the gestures that method is not
enough. **A rendering shows that a view was honoured. It cannot show
that the arithmetic behind the gesture is right**, because a graph
zoomed about its centre and a graph zoomed about the cursor produce
pictures that both look entirely reasonable.

So `test/test_view.cpp` asserts the two invariants that make the
gestures feel like anything:

- **Zooming holds the moment under the cursor.** Four steps in and four
  back out, checked to within a pixel's worth of time each way.
- **Dragging keeps the moment that was grabbed under the pointer that
  grabbed it**, and stops when the button is released, so a later hover
  is not a pan.

Both were watched failing. Zooming about the centre instead of the
cursor breaks the first; flipping the sign of the drag breaks the
second. Neither break is visible in a screenshot, which is the whole
argument for the test existing.

It is the only widget test in the suite, so it is the only one that
needs `gui` and `widgets`, and it chooses the offscreen platform in its
own `main` rather than trusting whatever ran it. The handlers are
protected and are reached through a subclass rather than by faking
events through a window system that is not there -- a synthetic click
would be testing Qt.

`plot_rect()` is public for this: the assertions have to be made against
the same rectangle the handlers use, not against a second guess at how
the margins are computed.

### 13.1.2 Pinch, because a phone has no wheel

Zooming was built on the wheel, which is a desktop instrument. A phone
has two fingers and no wheel at all, so without a pinch gesture the zoom
of sec 13 simply does not exist there.

It holds the same invariant the wheel does: **the moment under the
fingers stays under them.** Zooming about the middle of the widget
instead would slide the thing being pinched away from the fingers doing
the pinching -- which feels broken in a way no screenshot can show, and
is the reason sec 13.1.1 asserts the invariant rather than looking at it.

Fingers apart means see more detail, so the span shrinks: the reciprocal
of the scale factor, not the factor.

**Tried on the Fold 2026-10-29, and it slid away under the fingers.**
It had been written and compiled and never held by a hand. Three faults,
each now pinned by its own `test_view` case, which fails when that one
fix is taken out and no other:

- **The first finger is a mouse press too.** Its drag kept the press
  position and the view's start from before the pinch, so moving that
  finger panned from the old start at the new scale and the plot
  jumped. A pinch ends the drag.
- **The centre points are in screen coordinates**, and were read as the
  widget's own. The tests move the widget off the screen's origin so the
  two disagree.
- **The anchor ignored the fingers moving.** The moment under the LAST
  centre is put under the current one, which is zoom and pan together,
  the way two fingers do it.

### 13.2 The marks stop when they would lie

Below one sample per pixel the sample marks are not drawn.

Sec 3.11.3 makes the dots mean "a real sample, here". Drawn at a zoom
where twenty samples share a pixel they would merge into a band of ink
that implies a density of measurement nobody made, which is the
graph-that-is-wrong-while-looking-fine this project keeps refusing.
Absent dots say "zoomed out"; smeared dots say something false.

**This is a judgement made without being asked, and it is reversible.**
The min/max envelope this paragraph once named as the alternative is
built, and not as a replacement for the marks: it answers a different
question, what the mean hides, and is sec 13.2.1.

### 13.2.1 Zoomed out, the day's range is drawn behind the mean

The curve goes through each column's mean (sec 3.5). Zoom reaches ten
years across a window, and from about three months out a column holds
most of a day, so a line through daily means draws a mild season with
no afternoons and no nights in it. Graph quality wins here (sec 0):
**each column's lowest and highest temperature is filled behind the
line**, in the line's own colour at alpha 70, from the samples that
start in the column, broken where the line breaks.

Nothing changes at the ordinary views, and that was measured rather
than assumed. Where samples only climb or fall through a column, their
range is the stretch the line already crosses there and lies inside its
stroke and halo. Five-minute samples at five days across 792 pixels
reach 12 red pixels in the worst column with the band and 12 without
it. What shows is a peak or a trough inside one column, which is the
part the mean hides.

**Rejected: a band only where a column holds two samples or more.** At
the zooms where columns alternate between one sample and two, that cut
the band into specks at every peak. A column of one sample, or of none,
joins the band at its own value instead. A floor of a pixel's height
was dropped too: the halo already hides a band that thin.

Tested in `test_view`: one day per column of a -18 to -2 C cycle, whose
mean is flat, shows 350 of 356 pixels in a column with the band and 3
without it; the five-day view stays at the line's 12, and fails at 42
with the band drawn 3 C too wide. A warm fixture cannot ask the first
question: every evening is a grilling window, and its orange wash
counts as red.

**The readout says the range too**, after the mean: "-10.0 C (-18.0 to
-2.0)" for a column holding several samples that differ. Without it
the plot showed a day's swing and the readout, describing the same
column, gave only its mean. It is part of the temperature field, so it
survives where the narrow row drops the wind and the band.

## 14. Stations are discovered, remembered, and pinned

The station was a text field somebody had to know the answer to. That
is a poor way to start, and a worse way to recover: the station this
project ran against for months reports a dead thermometer (sec 12.14),
and finding a replacement meant querying an API by hand.

So stations are DISCOVERED -- from a coordinate, or by searching for a
place -- and then KEPT. The list a reader picks from grows rather than
being re-derived, so a station found on holiday is still offered at
home.

**Three states, and they are not the same idea.**

- **Known.** Heard of, remembered, offered in the list. Costs nothing:
  no requests are made for it.
- **Pinned.** Fetched, and SPARINGLY -- the backfill only, on its
  six-hour interval. Four requests a day each, and it is exactly what
  verification needs, since what a forecast must be scored against is
  history rather than the present moment.
- **Watched.** The one being looked at, fetched at the ordinary
  cadence: observations every ten minutes, current every five,
  forecasts, backfill. Exactly one at a time, and it is a preference
  rather than a fact about the world, so it stays in the INI while the
  station list lives in the archive (sec 12.2).

**The request volume is the reason for the distinction.** The API key
is scraped from Weather Underground's own site and shared with it, so
fetching everything remembered would multiply today's traffic by the
length of a list the user did not think of as a cost. Pinning makes the
cost visible and chosen, and the interface marks the pinned ones so it
is obvious which are spending requests.

**Remembering preserves the pinned flag**, which is why it is an upsert
rather than a replace. Discovery runs again whenever the coordinate
moves, and a rediscovery that reset the flag would unpin a chosen
station silently, at the moment somebody walked somewhere -- surfacing
days later as a station with no history. `first_seen_utc` is preserved
for the same reason: it records when this program first heard of a
station, not when it last saw it.

### 14.1 Two things the discovery endpoints lie about

Both were found by measuring rather than by reading, and both would
have been invisible in code review.

**`units` breaks `/v3/location/near`, and the error blames `format`.**
Every other endpoint in this project takes
`units=m&language=en-US&format=json`, so discovery inherited it and
answered 400:

    {"code":"LOCATION-SERVICES:400",
     "message":"'format' must be specified"}

with `format=json` plainly in the query. Bisected one parameter at a
time: `format` alone is 200, `format`+`language` is 200,
`format`+`units` is 400. **A message that names a parameter which is
present is worse than no message**, because it sends the reader to
check the thing that is right. Discovery sends its own query without
units.

**`updateTimeUtc` is not a heartbeat.** It looks exactly like one, and
a staleness rule was built on it -- drop any station that has not
reported for a day, so that a dead sensor never reaches the list. It
dropped the entire list. Measured: every station the endpoint returns
carries a timestamp about six weeks old, `ISTOCK877` among them, which
was confirmed reporting minutes earlier and holds 504 archived
observations. It is cached registration metadata. Nothing filters on
it now, and the field carries a comment saying why it is ignored rather
than being quietly deleted -- the next reader will have the same idea.

There is no liveness signal in this response. Whether a station is
alive is answered by asking it: `observations/current` returns 204 for
a station that is not reporting and 200 for one that is, which is how
`ISTOCKHO936` was ruled out while looking healthy in every other
respect.

### 14.2 The station is chosen from a list, and pinning is visible

The control was a text box somebody had to know the answer to. It is a
drop-down of what has been discovered now, nearest first, with the
pinned ones at the top and MARKED -- a bullet, which survives a narrow
screen, and bold, which survives a glance.

**Marking is not decoration.** Pinning is what spends requests, and a
cost the reader cannot see is one they did not choose. The same
argument puts the `Pin` checkbox beside the list rather than in a menu:
the state has to be reachable from the thing it describes.

**Still editable.** A station id somebody already knows should not
require finding it on a map first, and discovery only ever finds what
is near a coordinate it has been given. A watched station the list has
never heard of is added to it, which is the ordinary case on a fresh
install where the id came from a setting or the command line.

`Find...` asks for a place, and the answer is a CHOICE rather than the
first match. Searching for Gothenburg returns Gothenburg and then
Shlisselburg, in Russia, so a program that silently took the first
would send somebody four hundred miles east for a typo they did not
make. What happens to the chosen place is sec 14.2.2.

The list is rebuilt wholesale on every change rather than patched. It
is short, it changes only when discovery runs or a pin is toggled, and
a partial update is how a control ends up disagreeing with the thing it
describes -- which this project has already paid for twice.

Checked at both widths that matter: 1080 logical pixels, and the 320 of
the Fold's cover screen, where `* ISTOCK877  3.7 km` and the `Pin` and
`Find...` controls all keep their borders.

#### 14.2.1 A label is not an id

The list shows `ISTOCK877  4.0 km`, because the distance is what makes
one of ten choosable. The editable field hands that whole string back,
so committing it stored the label as the station and the next fetch
asked Weather Underground for a station called `ISTOCK767  0.3 km`.
Measured on the device -- the settings file came back holding exactly
that.

Selecting from the list was always correct; it reads `itemData`. It is
the typing path that was wrong, and typing is the path that exists so
that somebody who already knows an id need not find it on a map.

Resolved against the list rather than parsed. Splitting on the spaces
would work until a station id contains one, and this is a project that
has already been bitten by a format assumption holding until it did
not (sec 11.4).

#### 14.2.2 A place chosen is the place watched

Until 2026-12-10 the chosen coordinate was pinned and the station left
alone. Found on a phone with a fresh install: after choosing Lund the
graph stayed empty until the next heartbeat, the line went on saying "no
station pinned and no geocode set", the box showed ILUND86 although
nothing was watched, and a restart forgot it all. With a station already
watched it was worse: Lund's forecast was drawn, archived and scored
against Stockholm's thermometer, the two places on one axis of sec 2.6.7.

**So the nearest station to the place is watched**, saved like any other
choice, with the forecast at its own position. Within 20 km: further is
another town. With none that near, a station already watched stays and the
line says so; with nothing watched the forecast alone is shown, for that
run only.

**A quiet one is passed over.** The nearest to central Stockholm had
reported nothing for two days, and discovery's answer cannot say so (sec
14.1). A station that gives no reading while the forecast arrived is
quiet, and the next is tried, four in all; if none answers, the nearest
is kept. A station somebody picks is never moved from.

A listed station's position is now used at once rather than learned from
its first reading, so a quiet one that is chosen still gets a forecast.

Rejected: only listing the stations near the place and leaving the choice
to the reader. The search would appear to do nothing, which is what the
pinned coordinate was for, and the old station is one tap away.

### 14.3 The device's position is for discovery, and nothing else

**Except where nothing is watched** (2026-12-10): there is then no
forecast for it to move, and the nearest station that answers is watched
as if its town had been named (sec 14.2.2). A first run that is allowed
the position needs nothing typed.

A fix answers "which stations are near ME". It does NOT move the
forecast: somebody watching a station in Stockholm while standing in
Gothenburg must still be shown Stockholm's weather, and letting a
sensor change the forecast coordinate would be the
two-places-on-one-axis failure of sec 2.6.7 arriving through the
hardware. So a position goes to `discover_stations_at()` and never to
`set_geocode()`.

**Coarse, and once.** The nearest station is hundreds of metres away at
best, so precision buys nothing and `ACCESS_COARSE_LOCATION` is all the
manifest asks for -- a permission that asks for more than it needs is
one a reader is right to refuse. Once rather than continuously, because
watching the position would spend battery re-answering a question whose
answer barely changes.

**Every failure is the same failure from outside.** No positioning
source compiled in, none on the machine, permission refused, location
switched off, or no fix before the deadline: all end as `unavailable`
with a reason. The fallback is identical in each case -- search for a
place by name -- and it is the ONLY route on a desktop, so it is a path
that gets exercised daily rather than one that waits to be found
broken.

A deadline of our own is needed because a source that never answers is
the ordinary indoor case and emits no error while it waits.

**The reason goes on the control that offers the alternative**, not on
the freshness line. That was the first attempt and it was wrong twice
over: the line is rewritten on every fetch, so the message survives
until the next request and then vanishes unread, and it describes the
DATA rather than the device. The `Find...` tooltip carries the reason,
and an empty list gets the placeholder `no location -- use Find...`,
which is what a fresh install on a desktop shows.

#### 14.3.1 The package asks for more than the manifest does

The manifest requests `ACCESS_COARSE_LOCATION` and nothing else. The
built package requests both:

    uses-permission: android.permission.ACCESS_FINE_LOCATION
    uses-permission: android.permission.ACCESS_COARSE_LOCATION
    uses-implied-feature: android.hardware.location

`ACCESS_FINE_LOCATION` comes from
`Qt6Positioning_arm64-v8a-android-dependencies.xml`, which
androiddeployqt reads and injects. **It is visible only in the
artifact**: nothing in this repository asks for precise location, and
the section above would have been an honest description of the source
and a false one of the program somebody installs.

Removing it the documented Android way -- a `tools:node="remove"`
directive for the manifest merger -- is refused before Gradle sees it.
androiddeployqt parses the manifest itself and rejects the namespaced
attribute, so the merger never gets the chance.

Left as it is, and recorded rather than hidden. The alternative is
editing the deployed manifest between androiddeployqt and Gradle, which
would put a text substitution in the build for a permission that
changes nothing about what the program does: positioning is asked for
with `NonSatellitePositioningMethods` either way, and Android's own
dialog lets the reader grant approximate location whatever the manifest
requests.

**And a trap in the manifest itself.** XML comments cannot contain a
double hyphen, and this project's prose uses `--` constantly. Three
rebuilds were spent on

    Error in AndroidManifest.xml: Expected '>', but got ' '

which names neither the comment nor the character. The first version of
the comment happened to have none and built; every later edit added
one. A file that is prose-heavy and XML at the same time needs the
rule stated where the prose is written, which is why it is here.

**Nothing was borrowed from fuzzypickles.** It was worth looking, since
it is the sibling project with location code, but its GPS is `gpsd` on
Linux feeding the daemon's entropy pool; its Android spike lived in an
earlier generation its own notes record as gone; and its `client/geo.h`
is haversine distance and bearing, which this program does not need
because Weather Underground returns `distanceKm` with each station.

#### 14.3.2 A manifest permission is not a granted one

The first Android build asked for a position and never got one, and the
device said why:

    ACCESS_COARSE_LOCATION: granted=false
    ACCESS_FINE_LOCATION:   granted=false
    station: 0 rows

**Nothing had asked.** Declaring a permission in the manifest only makes
it requestable; since Android 6 it must also be granted at run time, and
nothing grants it but a dialog somebody answers. The locator created the
source, requested an update, and the platform refused it without ever
raising the question -- which from the desk is indistinguishable from a
phone that cannot see the sky, because both end in the same
`unavailable`.

`QLocationPermission` at `Approximate` accuracy is asked for before the
source is touched. Approximate rather than Precise so that three places
agree: the manifest, this request, and the
`NonSatellitePositioningMethods` the source is configured with.

Measured on an SM-N960F after the fix:

    ACCESS_COARSE_LOCATION: granted=true
    ACCESS_FINE_LOCATION:   granted=false

    qt.positioning.android: Positioning start
    qt.positioning.android: Single update using network
    qt.positioning.android: Stopping updates

Coarse granted and fine still refused, which is the point of asking for
the one rather than accepting both. `Single update using network` is Qt
honouring the non-satellite request. `Stopping updates` is twenty
seconds later: the deadline of sec 14.3 firing on the ordinary indoor
case, after which the list showed `no location -- use Find...` exactly
as it does on a desktop with no source at all.

**Only a device could have found this**, and only a device with somebody
holding it: the fallback is correct and silent, so a build that never
asks looks identical to a build that asked and was refused. What
separated them was reading the permission state out of `dumpsys
package` rather than watching the program's own behaviour.

### 14.4 Pinned stations are fetched sparingly, and one at a time

A pinned station gets the backfill and nothing else: yesterday's day of
observations, on a six-hour interval, four requests a day. That is the
whole cost of pinning, and it is deliberately the cheapest fetch that
is still useful -- a forecast is scored against HISTORY, so history is
exactly what a station needs to become verifiable while something else
is being watched.

**One at a time, and that is not a performance choice.** These answers
arrive on the same signal as the watched station's and carry nothing
saying whose they are. What makes an answer attributable is that
exactly one is outstanding. Getting this wrong would file one station's
measurements under another's id, which is not a bug that shows up as a
crash -- it shows up months later as a verification record that cannot
be explained.

Three things keep that true, and each was written for a failure this
project has already had:

- **A distinct product.** `observed_pinned` rather than `observed`, so
  the handler can tell them apart at all rather than inferring it from
  state.
- **The store only.** A pinned station's series never reaches the
  composite. It is not this location's weather, and drawing it would
  put another town's measurements on the graph.
- **A failure releases the slot.** Without that, one failed request
  occupies the queue for the life of the process and every other pinned
  station waits behind something that already ended -- the stalled
  socket of sec 2.4, in a smaller room. It is also not reported as a
  band failure: nothing on the display depends on it, and announcing it
  would put another station's trouble on the watched station's status
  line.

The watched station is skipped when the queue is built. It is fetched
properly and far more often, so queueing it would spend a request to
learn what it already knows.

Measured with `ISTOCK877` watched and `ISOLNA31` pinned, after one run:

    ISOLNA31     288 rows   temp 14.0..26.0
    ISTOCK877    504 rows   temp 12.0..26.0

One day for the pinned station, filed under its own id, while the
watched one kept its ordinary two.

### 14.5 Scoring follows the queue, not the watched station

Pinning fetches a station's observations sparingly, four times a day,
and sec 14.4 says why that is worth the requests: forecasts made while
the station was watched can still be scored after the view has moved on
to somewhere else. The Pin control says so in its own tooltip -- "keep
fetching this station's history, so its forecasts can be scored even
while another is being watched."

It was not true. The scoring sweep ran at the end of a fetch round for
`m_station_id` alone:

    if (m_history.is_open() && !m_station_id.isEmpty()) {
            const int checked = m_history.verify(m_station_id);
            m_history.expire(m_station_id, now);
    }

So a pinned station's observations arrived, were archived, and were
never used. Its queue never emptied, and `expire()` never reached it
either, so the rows it could no longer score leaked for ever -- the
exact failure sec 12.6 introduced expire() to prevent, reappearing for
every station except one.

**Nothing could report it.** The fetches succeeded, the rows arrived,
the statistics simply stayed where they were, and a station nobody is
looking at is one nobody is reading numbers off. It is this project's
recurring shape once more: not a check that fails, but work that never
runs.

The sweep asks the queue instead:

    for (const QString &station : m_history.stations_with_pending()) {
            checked += m_history.verify(station);
            m_history.expire(station, now);
    }

Driven by the queue rather than by an inventory of who is interesting,
which reaches three cases with one rule -- the watched station, a pinned
one, and one that is neither, whose queue somebody moved away from. That
third case had no route to being scored or expired under any
station-list rule, because it is on no list. It stops appearing here of
its own accord when its last row is scored or dropped, so nothing has to
remember to take it off.

The clock is read once for the whole sweep. Per station it would let a
sweep crossing a second expire two stations against two different
cutoffs -- a difference nobody could ever reproduce.

`verify_all()` is public for a reason worth stating: the defect lived at
the end of a fetch round, which is the one place a test cannot reach
without the network, and it survived precisely there. The test builds
three stations with identical queues, watches one, pins another,
abandons the third, and requires all twelve rows scored. Against the old
rule it returns 4.

### 14.6 A signal nobody connected, and the gate that finds the next one

Fixing sec 14.5 left a question worth asking of the whole tree, and it
is the one that lens suggests: what else runs for nobody? The cheapest
form of it is to count listeners. Sixteen signals are declared here and
fifteen had one. `verified` had none.

It was emitted for a consumer that was never written, so a program whose
entire purpose is scoring forecasts scored them and told nothing. The
consequence was small and precisely placed: `refresh_status` recomputes
the record note, and it runs on `updated`, which is emitted while a
response is being handled -- whereas scoring happens when the round
settles, after it. The note was therefore always one round behind, and
the round it was behind by is the only one anybody would notice. The
first time anything is ever scored, the verdict goes on reading `record:
none yet` until the next fetch, which is exactly the moment somebody is
watching to see whether it worked.

Connected now, which is what the emit always assumed.

**The instrument is worth more than the defect.** A signal with no
listener cannot be found by testing behaviour: on the common paths a
feature that never runs and a feature whose effect is produced some
other way look identical, and every passing case increases confidence in
the wrong mechanism. It also needs no sibling to compare against -- zero
is wrong on its own terms, which makes it one of the few structural
faults a machine can settle without judgement.

So `tool/signal_listeners.py` counts them on every `make style`, and it
was watched to fail: repointing this connection at `settled` makes it
name `verified` and exit 1. It carries an allow list that is empty, and
should stay empty while every signal this project declares is consumed
inside it.

Two of this project's last three defects were work that never ran rather
than work that ran wrongly -- the scoring sweep of sec 14.5, and this.
Neither was visible in output, both were visible in structure.

### 14.7 A timeout is not a failure, and the wrong word cost an hour

`--fetch-once` reported

    fetch-once: timed out after 30s
    fetch-once: 1 band(s) failed

on a run where FOUR bands were outstanding and none of them had failed.
The count came from the timeout incrementing the same `failures` the
band handlers use, so a single timeout was reported as one failed band,
and the four that were merely still in flight were described by nothing
at all.

Read as written it points at the key scraper -- the component sec 2.2
already documents as fragile and expected to break -- so the wrong cause
was also the believable one. The investigation it started went looking
for a broken extraction pattern. The same command succeeded on the next
run in under a second, which is what a transient hang looks like from
outside.

Now the timeout says what it is, and names every band that had not
answered:

    fetch-once: no answer within 0s from: observed current radar
                nowcast extended hourly
    fetch-once: they had not failed -- they had not answered yet

**The list is deliberately NOT `missing_bands()`**, and getting that
wrong once inside this fix is the part worth recording. That function is
the display's question and a narrower one: it leaves out radar and
extended on purpose, because they enhance bands that already have a
source rather than supplying one, and a complaint about them would mean
nothing to a reader (sec 2.6.6). A diagnostic asking what did not answer
must not inherit that judgement -- the first draft did, and a run where
only the enhancements hung would have printed an empty list and read as
though nothing were outstanding. The fault being fixed, reappearing
inside the fix.

Proved by forcing the path rather than by reading it: a zero-second
budget fires the timer before any reply can arrive, and the message
named all six. With the real budget the same command answers in about
0.33 s -- the key page is 1.6 MB and fetches in 60 ms on this link, so
30 s was never tight and has been left alone. The original hang was
transient, and no timeout would have been a better answer than a correct
report of one.

### 14.8 The old station's measurements went with its coordinate

`set_station` already drops the derived geocode, and sec 2.6.7.4 gives
the reason: a coordinate belonging to the previous station does not
describe this one, and keeping it aims the forecast bands at the old
station's garden while the observed band reads the new one. Two places
on one axis.

Its measurements do not describe this one either, and nothing dropped
them. The observed band stayed in the composite until a fetch for the
new station happened to replace it -- so in the window before that
lands, and permanently where it fails, the graph draws the previous
station's thermometer under the new station's name.

**It is worse than stale for exactly the reason the geocode was.** The
band still carries the old station's fetch time, so sec 2.4's staleness
check reports it healthy, and the one instrument that exists to catch a
band that has stopped being true says nothing. A wrong number that looks
fresh outranks every honest one on the same axis.

Dropped now, alongside the coordinate, and with it the loaded window and
the fetch stamp. Replaced by an empty series rather than removed,
because present-but-empty is what sec 2.6.6 counts as missing: the
display says the observed band is absent, which is true, rather than
saying nothing at all.

**The first version of the fix set that empty band unconditionally and
broke a test that was right.** A feed whose station is set at startup
has never held an observed band, and inventing one to report as missing
is an absence that was not there. The existing assertion -- nothing
asked for a range, so nothing is loaded -- caught it immediately, which
is the case for keeping assertions that look like they state the
obvious.

Found by asking what else is scoped to the watched station while
something else assumes otherwise, which is the same question sec 14.5
answered for scoring. That lens has now produced three defects: the
scoring sweep, the unheard signal, and this.

#### 14.8.1 Fixing one band left the fault in five

Dropping the old station's observations was right and was a third of the
job. The same argument applies to every band the composite holds, and
the version that fixed only `observed` left the identical fault in the
worst place available: `current` is fetched by station id and outranks
everything at the present instant (sec 3.3), so a stale one answers
"what is it doing now" with another station's thermometer. The observed
band at least describes the past.

The forecast bands go too, for a consequential reason rather than the
same one. They are fetched by COORDINATE, and this function has just
dropped the coordinate they were fetched for -- so they describe a place
the feed has stopped claiming. Where the geocode is PINNED it is not
dropped, it was never the station's, and neither are they: those bands
stay.

**That conditional is the part a test can get wrong by agreeing with
it.** A fix that simply emptied the whole composite passes every
assertion about the unpinned case, so the test carries the pinned one as
well, and it was proved by sabotage -- clearing unconditionally makes it
report that the radar band was dropped though its coordinate was pinned.
Without that half the test would have been evidence for a fix that
throws away four bands nobody asked it to.

The lesson is the one sec 14.5 already paid for, arriving through a
different door: the first fix was written for the band that had been
looked at, not for the class the defect belongs to. The question that
finds the rest is not "is this fixed" but "what else is keyed the way
this was".

#### 14.8.2 The complaint outlived what it was about

`band_failed` puts a message on the status line and it is never cleared.
That is deliberate as far as it goes -- a band that fails must not fail
invisibly, and sec 2.4 will not have the difference between a thin graph
and a wrong one living in a terminal nobody reads. What it must not do
is outlive the thing it was about.

`hourly: Connection refused` is a fact about a fetch for the previous
station, or for the coordinate derived from it. Once sec 14.8 drops
every band that describes that place, the message is the last thing left
claiming it -- and read on the status line under the new station's name,
it reports a fault in the station now being watched.

Cleared where the station changes, beside everything else that belonged
to the old one.

~~**It is not covered by a test**, there being no test binary for the
window layer at all.~~ **Covered since `9395009`, nine minutes after
this paragraph was written**, by
`test_window::changing_station_clears_the_old_error` -- which is named
after the fault this entry describes. The work this paragraph called "a
piece of work rather than an assertion" was done in the next commit and
the paragraph was never revisited. Left visible rather than deleted,
because the reasoning below about where the state should live is still
the reasoning, and because a gap claim that outlives its gap by a
quarter of an hour is worth seeing once. Moving the field into the feed, where the
station-change tests could reach it, was considered and rejected: the
other assignment to it is a history-open failure, which is not a band
and not the feed's to report.

**The real finding is the gap, not the line.** Every defect this session
found in the window -- a label stored as a station id, a value interface
that aborts on touch, and this -- was found by hand, on a device,
because nothing else could look. The store, the feed and the graph all
have suites. Whether the window earns one is a question for the
copyright holder, since it is a new test binary and a real cost, not a
change to make while passing.

#### 14.8.3 The model was cleared and the screen was not

Dropping the bands from the feed's composite is invisible. The graph
holds a COPY -- `set_composite` takes one by value -- so the model was
right and the display went on drawing the previous station's curves.

Nothing pushed the emptied composite through. The graph learns of a
change in exactly two places, `updated` when a fetch lands and
`view_changed` when somebody drags, and after a station change neither
is guaranteed: the refresh that follows usually succeeds a second later
and hides it, and where it fails -- which is the case the drop exists
for -- neither ever comes.

So the fix of sec 14.8 was correct and inert, and the thing that made it
look like a fix is the same thing that makes this class hard: on the
common path the wrong mechanism produces the right answer. It is the
rule this project has now met from three directions -- a correct
function is not a working feature, and the question to ask of a fix is
not whether it is right but whether anything consumes it.

Pushed explicitly where the station changes, along with the corrected
overlay and the status line, which are derived from the same data.

**Found by continuing to look after the fix was committed.** Nothing
else would have: at the time there was no test that could see the
window, so the fix and its inertness were indistinguishable from every
instrument this project had. ~~there is no test that can see the
window~~ -- **that stopped being true in the next commit**, `9395009`,
and `test_window::changing_station_clears_the_old_curves` now asserts
exactly this: an emptied composite that reaches the graph. Both halves
of the sentence were true when written and one of them was false nine
minutes later.

### 14.9 A freshness record kept per product, asked per station

The feed remembers when it last asked for each product, and `due()`
consults that to decide whether to ask again. Two of those products --
`observed` and `current_station` -- are requests about a STATION, so the
record and the question it answers are keyed differently, and nothing
said so.

`refresh()` hid it. It asks for both unconditionally, without consulting
`due()`, precisely so that changing station fetches at once. But it
declines while a round is outstanding, and changing station is something
somebody does exactly while watching a slow one. Then the next heartbeat
consults `due()`, finds the old station was asked a minute ago, and
declines as well -- so the new station's measurements arrive an interval
late, ruled fresh on the strength of a question about somewhere else.

Reset now where the station changes, beside the geocode and the
backfill, and only for those two: the coordinate bands belong to the
geocode and are already handled where it is dropped.

**The comment in `forget_location_freshness` is where this was hiding,
and it has been corrected rather than left.** It said the two needed no
reset at all, because refresh() asks for them unconditionally. That is
true, and it is not enough -- and a reader arriving with exactly this
question would have been told there was nothing to look for. A rule
stated with a reason that only holds on the common path is worse than
one stated flatly, because the reason is what stops the next person
checking.

The test writes the freshness record directly, which is why the test
class is a friend -- `attempt()` would put a request on the wire, and
what is under test is the bookkeeping either side of one. Same device as
`bbq_wu_key_source`'s, which this tree already uses for the same reason.
Making `due()` public was tried first and withdrawn: it is genuinely
internal, and the seam wanted here is a test's, not an API's.

### 14.10 The window has a suite now, and it was sabotaged before it was believed

Every defect this layer produced was found by hand, on a phone: a
display label written to the configuration as a station id, a value
interface that aborted the process on touch, an error message that
outlived the station it described, and a fix to the feed that the graph
never saw. The store, the feed and the graph all had suites. The window,
which is where the parts are joined, had none -- and joining is exactly
what was going wrong.

`test_window` is the twelfth binary and the largest link in the suite,
deliberately: what it exists to check is the WIRING, which is precisely
what a narrower link would stub out. It reaches `watch_station` and the
controls through a `friend`, as `bbq_wu_key_source` and `bbq_wu_feed`
already do, because the public surface here is `begin()`, and `begin()`
fetches.

**Two guards, and both had to be got right before any result meant
anything.**

The window WRITES real configuration -- `watch_station` calls
`bbq_settings::set_station` -- so a run would otherwise rewrite the
station somebody is watching. `QStandardPaths::setTestModeEnabled` was
used first and removed: it protects the real file and it OVERRIDES the
environment, so pairing it with an `XDG_CONFIG_HOME` redirect is not
belt and braces -- test mode wins, and the run leaves a settings file in
`$HOME` on a machine whose owner did not ask for one. The environment is
set before `QApplication`, which is when Qt resolves and caches those
paths.

The assertion that caught it is worth copying: it asks whether the
config location is under `$HOME`, not whether it looks like a test path.
The first version asked the second question, passed, and was wrong --
`~/.qttest/config/test_window` satisfies "contains test" and is still in
somebody's home directory.

And `watch_station` refreshes, which fetches. An application-wide proxy
pointing at a closed port on loopback means a request that escapes
cannot leave the machine. This project scrapes a key it is not licensed
to have; a suite firing at a third party on every run would be wrong
whatever it was measuring.

**Then all four cases were sabotaged, one at a time, and each produced
exactly one failure -- the right one.**

    label resolution removed    -> a_label_is_not_stored_as_a_station_id
    composite push removed      -> changing_station_clears_the_old_curves
    error clear removed         -> changing_station_clears_the_old_error
    pin write removed           -> pinning_marks_the_station_in_the_store

The second is the one this binary was built for. It is the defect of sec
14.8.3, which was committed as a fix, was inert, and was found by
chance; it now names itself in under a second.

### 14.11 The record line has never been drawn, and it was wrong

Verification has been empty on every machine this has ever run on. A
forecast is scored only once the hour it predicted has been observed, so
until this week nothing had a score, and the code that reports one had
never had one to report. The line that says how well a band has done is
the reason the whole store exists, and it had never rendered.

It was wrong. The bias was written as

    note += QStringLiteral("  bias %1 C")
                    .arg(temperature.bias, 0, 'f', 1,
                         QLatin1Char(temperature.bias < 0 ? '-' : '+'));

and `arg`'s fifth parameter is the FILL character -- used to pad to a
field width, which here is zero. So the sign never appeared, and a warm
band printed `bias 1.2 C`: exactly the string the comment three lines
above says must not be produced, since "a band that runs warm and one
that runs cold are different problems and 1.2 says neither".

**A cold band read correctly the whole time**, because its minus comes
from the number rather than from the code, and that is why nothing ever
looked wrong. It is the shape sec 14.5 and sec 14.8.3 both had: the
common case produces the right answer for a reason other than the one
intended.

The sign is written explicitly now, and the test is a PAIR. A single
case cannot ask this question -- the cold one passes whatever the code
does -- and the pair was proved from both sides: without the fix the
warm case fails, and with the sign hardcoded to `+` the cold case fails.

**Seeding a score is the only way to look at this before the weather
obliges**, which is the argument for `set_verification` existing at all.
It is documented as a diagnostic that must never be aimed at the real
archive, and this is what it is for: the first real score will land on a
phone, days from now, with nobody able to check it against anything.

### 14.12 The box named one station while the program read another

`--station` overrides the configuration for a run and deliberately does
not write to it, so that trying a station out leaves the configured one
alone (sec 14.9's neighbour, and the right rule). The station list did
not know that. It selected `bbq_settings::station()` -- the configured
station -- while the feed read the override, so the control whose entire
job is to say which place this is named a place the program was not
reading, with every number beside it computed from another.

Found by looking at a rendered shot rather than by reasoning: the box
said `ISTOCK822` and the record line beside it said `hourly @4d bias
+14.0 C` for `ISTOCK877`. That is what `--shot` is for, and it is the
second time in this project that a picture has answered a question no
amount of reading the code had raised.

Both the list and `watch_station`'s no-op guard key off the feed now.
The guard mattered for the same reason in the other direction: compared
against the configuration, a run under an override would treat choosing
the CONFIGURED station as a no-op -- the one selection that actually
has to move the feed, since that is precisely where the two disagree.
On every ordinary run the two strings are identical.

**The shot also drew the corrected band for the first time.** That
overlay has never appeared on any machine, for the reason sec 14.11
gives: it needs verification rows and there have never been any. Seeding
2 C per lead bucket into a scratch store and rendering it shows the
dashed curve sitting below the raw forecast and diverging with lead,
which is what a bias that grows with distance should look like.

And a correction to a first reading of that picture, kept because the
mistake is instructive: the record line said `+14.0 C, n=220` where the
seed had reported `bias 2.00 C per lead bucket, n=50 each`, and the
first conclusion was that something had polluted the scratch store. It
had not. The seed scales the bias BY bucket -- so the four-day bucket is
2.0 x 7 -- and `n` is `qMax` of the temperature and rain counts, which
is the rain sample. Both numbers were right and the reading was wrong.
Checking the table settled it in one query, where the alarm would have
sent somebody looking for a data-corruption bug that does not exist.

### 14.13 A station that stops reporting is said, and another offered {#silent-station}

Status:  settled 2026-12-20
Decides: silent-station

ISTOCK877, the station this machine watched, sent its last reading on
2026-10-28. Found 2026-12-20 by reading the archive for something else: for
53 days the applet had drawn a whole-looking graph of forecasts, with no
measured curve, no reading now and nothing scored, since all three come from
the station. All the window said was "missing: observed current" and an HTTP
status under the graph, which sec 14.8 and 12.13.3 put there for a fetch that
fails and a station some hours late. The station is half the program and its
loss was told as a detail.

So once a round settles with a forecast and without a reading, and the
archive holds nothing from the station for a day, a note over the graph says
since when, and offers two things:

- **Find another nearby** goes the way Find takes to a town (sec 14.2.2),
  from the silent station's own place: the nearest that answers within 20 km
  is watched. Where none of them does, the watch comes back and the note
  says that as well.
- **Keep it** stores the station in `kept_silent_station` and the note stays
  away for that one, since a station can come back and its archive is worth
  waiting for. Another falling silent is said again.

**Rejected: moving by itself.** Sec 14.2.2 has that a station somebody
picked is never moved from, and the archive, the record and the correction
all belong to a station.

## 15. A fetching server, published statically

**Proposed by the copyright holder 2026-08-31, decided and built
2026-10-22.** A machine that is always on fetches the bands, writes them
as signed files, and serves them; the applet asks that first and falls
back to the providers it uses today. Sec 15.1 to 15.11 are the design as
it was argued, forks and all, and read as history: what was decided is
sec 15.5, what was built is sec 15.12, and the publisher's split from
the applet is sec 15.13.

### 15.1 What it is actually for

The obvious reading is caching, and that is the least of it.

**The phone only fetches while somebody is looking at it.** Qt stops the
activity when the screen locks, so the archive advances when the app is
opened and not otherwise -- which is why the launch-time backfill of sec
12.13 exists at all, and why two days of observations arrive in one
burst rather than continuously. A server fetching on its own clock ends
that, and it is the precondition for two things already wanted: a home
screen widget has nothing to show without background data, and
verification cannot accumulate for a station nobody opens.

**It also collapses the request budget.** Sec 2.5 asks for sparing use
of a key this project is not licensed to hold, and today every device
scrapes its own and fetches its own. One fetcher for several clients is
strictly fewer requests against WU, not more.

**And it fixes a divergence that already exists.** The desktop archive
and the phone archive are different databases with different stations in
them -- ISTOCK822 with six observations on one, ISTOCK877 with 542 on
the other. Neither is wrong and they will never agree. One published
archive is one answer.

### 15.2 It is a provider, which sec 2.7 already allows

Nothing in the client needs a new concept. Sec 2.7 settled that the
internal series is the project's own and that every provider, WU
included, is a translation into it -- so this is one more translation,
placed first in the chain. That is why the proposal is cheap on the
client side and expensive on the other.

**Static files rather than an API**, which is the holder's framing and
the right one: no dynamic server, no request handling, no attack
surface, and any web server or object store will do. The fetcher writes
a directory; something else serves it. **That something is now this
project's own daemon, not a web server (sec 15.12.2)**; the files are
still prebuilt, so the request handling stays trivial.

### 15.3 The trap to design against first

**A published band must carry when it was FETCHED, not when it was
published or served.** Sec 2.4's whole instrument is the age of the
oldest band, and sec 12.8 already records the same trap one layer down:
reading a series back from the store stamps it with the fetch time
rather than the read time, because "a store read that stamped itself as
new would make the staleness check report a dead feed as healthy every
time the view moved".

A server gets that wrong more expensively. If the publish stamps itself,
every client reports a healthy feed forever, because the file is always
fresh even when the fetcher behind it died a week ago. The staleness
check would be structurally incapable of firing -- the vacuous pass, at
the scale of every device at once.

### 15.4 Decided, 2026-08-31

The holder answered the three that change the shape, and each answer
takes the larger option:

- **A service others could use.** Not a private box on the LAN: other
  people may point a client at it. So the published format is a
  contract that has to stay stable for strangers rather than something
  this project can break when convenient, and the geocode question is
  live -- a published file says where a station is, and the watched one
  is somebody's garden.
- **The server verifies too**, not only publishes bands. It keeps the
  archive, scores continuously and publishes the record. This is the
  answer that makes verification actually happen: sec 12.16 measured
  why nothing has scored, and every reason there is a device nobody
  opened. It also makes the bias correction one shared opinion rather
  than each device's own, which is a change in kind and not only in
  place.
- **History is published**, not just the current bands. A fresh install
  rebuilds months in one request, and losing a device's archive stops
  mattering -- which stopped being hypothetical this week when the
  phone's 542 observations went with an uninstall.

**Serving WU's data onward was chosen knowingly.** Sec 8.1 draws the
line -- keeping something on one machine and publishing it are different
acts -- and the option was put with that cost stated. It is recorded as
the holder's decision because it is theirs and nobody else's.

### 15.5 Decided 2026-10-22, and what is still open

The holder answered three of the four questions this section held:

- **Retention: all of it.** Every observation is kept and published,
  so the format has to pack hard and still be seekable -- a client
  asking for last week must not download a decade.
- **The format is binary**, and so is the protocol, because the
  service may reach thousands of clients. That makes `situ` the
  candidate to evaluate before anything is hand-rolled (the standing
  instruction in `build-and-commit.md`). Its tree carries examples
  that describe varints and `coded` (compressed) regions, so it is a
  real candidate rather than a formal one -- but whether it fits is
  settled by writing the schema, not by reading its feature list.
  **Evaluate it with the tree's `bin/situc`, not the installed one**:
  `/usr/bin/situc` dates from 2026-08-05 and is far behind the tree,
  and both print `situc 1.0`, so the version string cannot tell them
  apart.
- **It must not need systemd.** None of the holder's machines run it,
  but systemd hosts should still work. The fetcher is already a
  one-shot `--fetch-once`, so this is about what invokes it, not about
  the program.

**Measured, to size the format**: the desktop archive's ISTOCK877 rows,
2609 observations over 16 days, packed column by column -- zigzag
varint deltas of time, duration, temperature x10, precipitation rate
x100 and wind x10, which is the finest resolution the data carries --
came to 6.4 bytes a row, and 2.5 after zlib (2.3 with xz), against
about 90 in SQLite (sec 12.1). That is roughly 260 KB per station-year.
n is one station in one fortnight of late summer, so it sizes the
design and does not promise a number.

The fourth, whether clients keep their own archive, was answered the
same day: **the applet reads from vibes.se and scrapes only when the
server is gone** (sec 15.12). Its store stays, as the cache the graph
already reads from (sec 12.8) and as the archive of whatever it had to
scrape for itself.

## 18. Three gates that can report success having checked nothing

Reported from claude-guidelines 2026-09-03, from a sweep of all seventeen
trees for that one shape. Recorded rather than fixed; each is this
project's call.

~~**`src/wu/fetch_once.cpp:421` prints "every band answered" over bands
that were never requested.**~~ **Fixed in sec 16.39.** The guard above it at 417 is `if (failures > 0 ||
timed_out)`, and `failures` is incremented in exactly one place -- `++failures;`
at line 292, inside the `band_failed` handler. So it counts bands asked and
refused, and never bands that were not asked.

`bbq_wu_feed::refresh()` at `src/wu/feed.cpp:864-882` starts the four
forecast bands only under `if (m_have_geocode)`. With a station and no
geocode it issues `observed` and `current_station` alone. The geocode is
normally back-filled from the observed reply at `feed.cpp:331-343`, but that
path sits inside `if (!rows.isEmpty())` and `if (first.contains("lat"))` --
so an HTTP-200 observed reply with an empty or lat-less `observations` array
falls through it and emits no `band_failed`. The tool settles on two
requests, prints the green line and returns 0, having never requested
nowcast, hourly, extended or radar. The `missing` line above discloses part
of it, but `missing_bands()` deliberately omits radar and extended
(`fetch_once.cpp:345-353`), and the summary line and the exit code -- the two
things a script reads -- are both wrong.

**`tool/android.mk:464`: an absent apksigner exits 0 where the branch ten
lines below says an unknown signer must not.** That file states it itself at
472-475: *"so the signer is UNKNOWN. That must not read as a pass: it is how
a debug-signed release ships."* Both branches end in the same state and exit
with opposite codes, so `make check-apk` continues with the signature never
verified. This is not really this project's bug: `tool/android.mk` is
byte-identical (md5 68476c1b) in bbq-predictor, beerssh, hydra and
fuzzypickles, and the source in claude-guidelines differs only by sync's
provenance header and carries the same `exit 0`. One defect, five copies,
and the fix belongs in the source -- which makes it a change to four
projects' release paths and the copyright holder's call rather than a
passing session's.

**`Makefile:404`: `style-signals` is missing from `.PHONY`.** Its two
siblings are declared; this one is not. Verified in a scratch copy: with an
ordinary file named `style-signals` in the tree root, `make -n style` emits
only the two `style_gate.py` lines and exits 0, `tool/signal_listeners.py`
never runs, and `make check` reports success having inspected nothing on
that axis. Low likelihood, and it matters because of what this project wrote
at `Makefile:311-314`: *"A signal nobody connected is not a compile error,
not a warning and not a failing test -- the emit runs and nothing happens.
Twice now that has been how a feature was missing rather than broken."*

About 43 candidates were read here. The rest were sound, and the negative is
worth as much as the hits: the Qt test targets, the Android build guards and
the style gates all refuse rather than pass.

**A fourth, found 2026-10-23 in this tree's own CI: the suite step could
not fail.** It ran `make test 2>&1 | tee test.log`, and a pipeline's
status is its last command's, so the step had tee's. The first green
run after a day of red builds said `test: 22 binary(ies), 1 failed` in
its log -- test_publisher, whose `--version` check read stderr and
stdout merged, so Qt's warning that the C locale is not UTF-8 came
first. The step now writes the log, prints it and exits with make's
status (49e59e3). The day of red had its own message of the sec 19
kind: the Makefile's submodule rule said "this is not a git checkout"
for any refusal by git, when git's reason was a checkout owned by
another uid, and it quotes git now (fcdbc88).

## 19. Two messages that name a cause the code never tested

Reported from claude-guidelines 2026-09-03, from a second sweep of all
seventeen trees. **All three fixed 2026-10-23**, each noted below.
Section 16 has this project's three gates that can pass having checked
nothing; these are the messages.

~~**`src/wu/fetch_once.cpp:343-364` — "they had not failed, they had not
answered yet" about bands that failed.**~~ **Fixed 2026-10-23:** the
bands `band_failed` named are collected and left out of the list, and
when none is left the message says what was outstanding was not a band
rather than printing an empty list under the old sentence.

**Tested since 2026-10-24, and the fix was half a fix.** The decision
moved to `src/wu/fetch_verdict.h` (`bbq_fetch_unanswered`,
`bbq_fetch_timeout_message`), beside the verdict, where test_feed
reaches it; `fetch_once.cpp` has a main and links into nothing. Writing
the test found the other half. Radar and extended settle silently on
failure or an empty reply -- deliberately, as below, so the display
carries no permanent error outside MET's coverage -- and so after a
timeout they were still named as having "not failed". They settle
through `band_quiet` now, a signal nothing on screen hears and the
diagnostic does: it prints them as `none` with the reason, not in quiet
mode, and counts them settled. test_feed asserts the table, and
test_feed_server runs a round through its refusing proxy and asserts
that both bands settle quietly and neither is announced as failed.
Sabotaged: dropping radar's `band_quiet`, and ignoring settled bands in
the helper, each failed its own test.

The list it prints is built from `composite.band(band) == nullptr`, which
is absence from the composite. A **failed** band looks identical:
`feed.cpp:370-372` emits `band_failed` and finishes without touching the
composite, and `fetch_once.cpp:285-293` has already printed `FAIL` for
that band four lines above. The met.no and Open-Meteo failure paths
(`feed.cpp:190-191, 226-228`) finish silently, so nothing anywhere
contradicts the claim. `bbq_wu_product_name` and `bbq_band_name` share
spellings, so the same token appears in both lists in one run -- printed
as FAILED and then as "had not answered yet".

The comment at `:316-333` records the previous defect here, which was
calling a timeout a failure. **The fix over-corrected into asserting the
negative**: it now says what did not happen, from evidence that cannot
tell the two apart.

~~**`tool/build-openssl-android.sh:107-110` — a remedy for a case that
cannot reach it.**~~ **Fixed 2026-10-23:** the message says apt fetched
a source it did not unpack and names dpkg-dev.

    "apt-get source produced no source directory.
     Check that a deb-src line is configured"

Under `set -e` the missing-`deb-src` case exits 100 at `:99` and never
reaches this message; demonstrated. What does reach it is `apt-get source`
exiting 0 without leaving an `openssl-*` directory -- apt's own "Check if
the 'dpkg-dev' package is installed" case. Those readers are sent to edit
a `sources.list` that is already correct.

~~**Lower confidence, recorded without a claim:** `fetch_once.cpp:275-278`
prints "`--geocode wants LAT,LON`" for a malformed value read from the INI
file, naming a flag that was never passed.~~ **Fixed 2026-10-23,** and
confirmed: the value now travels with where it came from, so a bad
settings override is reported as "the geocode override in <file> is
'59.3', which is not LAT,LON", seen with one written there. `src/main.cpp:456-459` phrases
the parallel case correctly.

Also workspace-wide rather than this project's: `Makefile:328` uses
`test -d .git` as the "is this a git repository" test, which is false in a
worktree and in a submodule checkout. Sixteen of seventeen trees carry it;
recorded in claude-guidelines' decision list.

### 15.6 The fetching half, packaged and on a timer

**Built 2026-09-04 at the copyright holder's request**, and it is the
first slice of sec 15 rather than the whole of it: the server FETCHES
and SCORES on its own clock. It does not publish. Sec 15.5's format
questions are unanswered and a wire contract guessed at now would be one
somebody has to keep.

That slice is worth having on its own, because it is the one that fixes
sec 15.1's real complaint. A phone only fetches while somebody is
looking at it, so the archive advances in bursts and verification cannot
accumulate for a station nobody opens. A timer on a machine that stays
up ends that, and everything downstream -- the correction, the verdict,
the record line -- has been waiting on nothing else.

**It is the existing binary, not a new program.** `--fetch-once` already
fetches every band, archives what arrives, verifies what can be verified
and queues the correction, because those live in the feed rather than in
the window. A `oneshot` service running it under `QT_QPA_PLATFORM=
offscreen` is the whole of the daemon, and there is no second
implementation to keep in step.

Details that are decisions rather than mechanics:

- **Five minutes**, matching how often a station reports. Asking more
  often spends somebody else's quota for nothing (sec 2.5), and
  `RandomizedDelaySec` spreads machines that run this so they do not all
  ask at the same second.
- **It refuses to run without a station.** `BBQ_STATION` is unset in the
  shipped `/etc/default/bbq-predictor`, and the service exits 78
  (`EX_CONFIG`) saying so rather than fetching for a station nobody
  named.
- **`DynamicUser` and `StateDirectory`**, so the archive lives in
  `/var/lib/bbq-predictor` owned by an account that exists only while
  the service runs. It talks to three weather APIs and writes one file;
  the unit says so in `RestrictAddressFamilies` and `ProtectSystem`.
- **The licence is stated as UNDECIDED**, following raidcfgd's wording,
  which is a statement of fact rather than a grant. `debian/copyright`
  also records that the key is scraped against WU's terms -- a
  distribution question rather than a licensing one, but one that lands
  on whoever decides to publish a package, at the same moment.

**Packaging found a defect nothing else could.** `make install` had been
broken since the Android application id was introduced: it installed
`packaging/$(APP_ID).desktop`, and `APP_ID` became
`se.vibes.bbq_predictor` -- a legal Java package name, with an
underscore -- while the desktop entry and icon have always been
`se.vibes.bbq-predictor`. The target had looked for a file that never
existed, and nothing noticed because nothing in the build or the gates
installs anything. `DESKTOP_ID` is separate now.

### 15.6.1 What the package installs, and what it deliberately does not

`make deb` drives `dpkg-buildpackage` against a `dh` rules file, which is
what every sibling that packages does. The build runs the whole suite on
the way through, because `dh_auto_test` calls `make test` -- so a package
is not produced from a tree whose tests fail. That is why the build takes
longer than ten minutes and has to be started in the background.

Four defects were found by packaging that nothing else could have found,
and all four are the same shape: **something that is true of a hand-built
copy and false of an installed one.**

- **The environment file landed as `/etc/default/bbq-predictor.default`.**
  `dh_install` copies a basename verbatim; it does not rename. The source
  is `packaging/default/bbq-predictor` now, named for where it goes.
- **`libqt6sql6-sqlite` was absent from `Depends`.** `dpkg-shlibdeps`
  reads ELF headers, and a Qt SQL driver is opened at run time by name --
  so it appears in no header and was invisible. The archive could not
  have been opened on a machine that happened not to have it, which is
  the whole of what the timer does. It is named explicitly now, with the
  reason beside it, because the next person to read that line will
  otherwise wonder why one dependency is hand-written.
- **Both units cited a file the package did not install.**
  `Documentation=file:///usr/share/doc/bbq-predictor/project.md` pointed
  at nothing. `debian/bbq-predictor.docs` installs it, and
  `dh_compress -X.md` keeps it readable at the name the units give --
  gzipping it would have left the citation dangling by a different route.
- **`make install` had been broken since the Android application id
  landed.** It installed `packaging/$(APP_ID).desktop`, and `APP_ID`
  became `se.vibes.bbq_predictor` -- a legal Java package name, with an
  underscore -- while the desktop entry and icon have always been
  `se.vibes.bbq-predictor`. The target looked for a file that never
  existed, and nothing noticed because nothing in the build or the gates
  installs anything. `DESKTOP_ID` is separate now.

**What is not installed is the publishing half**, and that is deliberate
rather than unfinished-by-accident. When this was written sec 15.5's
questions were all open; the holder has since settled retention, a
binary format and no systemd dependency, and the format itself is still
to be designed -- a format guessed at is one somebody has to keep
answering for. The fetching half is useful without it and is what sec
15.1 actually complained about.

**The units are verified, and sec 15.11 says how far.** This machine has
no systemd -- pid 1 is `init` -- which for a while meant
`systemd-analyze verify` could not be run at all. It can: the check needs
the systemd PACKAGE, not systemd running, and a container supplies that.

### 15.6.2 A quiet station is not a failed run

Running that command line found a defect in the program rather than in
the packaging, and it is one only a timer could have surfaced.

`--fetch-once` returned 1 for any failed band. A five-minute timer would
therefore have marked itself failed every time a station went quiet for
an hour -- which sec 12.13.1 establishes is ordinary, not exceptional --
while the other six bands answered, their rows landed in the archive, and
verification accumulated exactly as intended. The exit code called that a
failure. It is the daemon working.

The tempting fix was `SuccessExitStatus=1` in the unit, and it is the
wrong one: a total outage also returns 1, so the unit would have
forgiven the case it exists to report. **A pass that includes the failure
is worse than no check**, and it would have been quoted afterwards as
evidence the fetcher was healthy.

So the program says which. **Coverage of now is the test**, rather than a
count of what failed, because it is the question the archive cares about:
something described this moment and was written down.

    0  every band answered
    3  some band failed, but the composite still covers now
    1  nothing covers now -- this run stored nothing usable
    2  a configuration error

The unit forgives 3 by name. Both branches were watched rather than
reasoned about: a quiet `ISUNDB5` returned 3 with the archive advanced,
and the same command under `unshare -rn` -- no network at all -- returned
1 saying "nothing covers now". Without the second run, `SuccessExitStatus`
would have been a line nobody had seen fail.

### 15.6.3 Settled, and what is still the holder's

Settled while building it:

- **Five minutes**, matching how often a station reports. Asking more
  often spends somebody else's quota for nothing (sec 2.5), and
  `RandomizedDelaySec` keeps every machine running this from asking at
  the same second.
- **It skips rather than fails when unconfigured.** `BBQ_STATION` is
  unset in the shipped `/etc/default/bbq-predictor`, and the check is an
  `ExecCondition`, not a test inside `ExecStart`: a non-zero
  `ExecCondition` SKIPS the run and says why, where the same exit from
  `ExecStart` marks the unit failed. Somebody who installed the package
  for the applet alone would otherwise collect a failed unit every five
  minutes for ever.
- **The service carries no `[Install]` section.** The timer is what
  triggers it, and a service that can also be enabled on its own is a
  second way to run it that nobody asked for.
- **`DynamicUser` and `StateDirectory`**, so the archive lives in
  `/var/lib/bbq-predictor` owned by an account that exists only while the
  service runs.

Open, and not decided here:

- **The archive the timer builds is separate from the applet's.** A
  desktop user running the applet has one in their home directory and the
  service has another in `/var/lib`. Whether they should be the same
  store -- and if so which way the sharing goes -- is sec 15.5's question
  arriving early, and is the holder's.
- **`Standards-Version` is 4.6.2** and the current standard is newer.
  Not raised as a finding; recorded so nobody re-derives it.

## 15.7 One word, two concepts -- and the misdiagnosis it caused

Chasing a suspected defect that did not exist, 2026-09-04. The value is
not the answer, which is "nothing was wrong". It is what the wrong
question turned up on the way, which is the shape *a wrong guess is a
cheap way to make a tree explain itself* predicts.

**The observation was real and the mechanism named for it was wrong.**
A screenshot of the phone showed `Station: ISTOCK877` with the `Pin` box
UNCHECKED, and the settings file held `station=ISTOCK877` with no pin key
of any kind. Read as one fact that looked like a pin that had failed to
survive an upgrade, and reported as such.

It had not. Pulling the device's archive -- both files, because the WAL
held 2 MB the main file had not absorbed and the main file alone would
have been a stale reading of the same store -- answers it in one query:

    id          pinned  km    last_seen
    ISUNDB5     1       0.35  2026-09-03 14:01:49
    ISTOCK877   0       2.06  2026-09-04 09:46:53

`ISUNDB5` is pinned, and stayed pinned across the upgrade. **The
checkbox was right, the settings file was right, and the reader was
wrong**, because two different things in this tree are called pinned:

- **`bbq_settings::station`** -- the WATCHED station, the one being
  looked at, fetched at the ordinary cadence. This is what the `station=`
  key holds.
- **`bbq_station::pinned`** -- a per-station flag in the store, meaning
  that station gets the sparing backfill and nothing else.

The `Pin` box drives the second and displays it *for the watched
station*. So a watched station that is not pinned shows exactly what was
seen, and it is correct.

**`history.h` says outright that they are separate ideas**, and it is
the file that is right:

    The watched station -- the one being looked at -- is fetched at the
    ordinary cadence and is a separate idea from this flag.

**`settings.h` called the watched station "the pinned station"**, and
that is the sentence the misdiagnosis was built on. It has been
corrected, and it names this section so the next reader gets the history
rather than a bare assertion.

**The collision originates here, in this document.** Before sec 13 there
was one station and "the pinned station" meant it -- secs 2.6.5, 2.6.7.2,
4.3 and others still use the word that way, correctly for when they were
written. Sec 13 then gave the same word to a new and deliberately
different concept, and nothing reconciled the older text.

**Not resolved by rewriting the older sections.** Those are a record of
what was decided when, and a sweep that rewrote them would be editing
history to tidy vocabulary. What is fixed is the one place the two
meanings actually contradicted each other in code. The rule to read this
document by: **before sec 13, "pinned station" means the watched
station; after it, the word means the backfill flag and the watched
station is called watched.**

`code-style.md` asks for one word per concept, in the type name, the file
path, the subcommand and the documentation. This is the inverse and is
worse than the synonym it warns about: a synonym reads as two concepts
and makes a reader look twice, while one word for two concepts reads as
one and makes them not look at all.

### 15.7.1 What the wrong guess actually turned up

**The backfill re-asks for a day it already holds whole.**

`attempt_backfill` fetches yesterday unconditionally. It never consults
the store, so a launch spends one request for the watched station and one
for each pinned station, every time, whether or not that day is already
complete in the archive. Within a run it repeats on the six-hour
interval; across runs there is no memory at all, because
`m_backfill_attempted` and `m_pinned_attempted` are plain members and are
persisted nowhere.

**The startup fetch itself is deliberate and is not the finding.** Sec
12.13 settled that: the heartbeat refuses to run while anything is
outstanding, a launch has everything outstanding, and a phone that is
opened and backgrounded may never reach an idle beat. What is missing is
only the short-circuit -- **the store already knows the answer, and is
asked only after the request has been spent.** `check_day_is_whole`
computes exactly "is this day complete" and runs on the REPLY.

**The row count cannot show this, which is why it survived.** The archive
writes through an upsert, so re-fetching a day it already holds changes
nothing: `ISUNDB5` reads 288 rows for 2026-09-03 whether that day was
fetched once or forty times. A measurement that cannot distinguish the
two is not evidence the behaviour is fine -- it is the vacuous pass with
a row count standing in for a green tick.

**Fixed, with the watch-it-fail below.** The store is asked first now,
and a day it already holds whole is declined.

### 15.7.2 The skip, and watching each half of it fail

`backfill_day_wanted(station)` answers with the day to fetch, or an
**invalid** `QDate` when there is nothing worth asking. Both call sites
consult it -- `attempt_backfill` for the watched station and
`pinned_worth_fetching` for the rest -- so the decision exists once.

**The arithmetic is shared with the reply-side complaint rather than
reimplemented.** `day_short_by()` is the whole of it, used by the skip
that declines a fetch and by the check that complains a reply left a
hole. They must not drift: **a skip that declined a day the complaint
would then call short would be a hole nobody could ever fill.** Sabotage
3 below proves the sharing is real rather than intended.

**Not knowing answers "ask".** An unopened store or an empty station
returns yesterday, because neither can be established and declining on
the strength of not knowing would turn an unopened store into a silent
refusal to ever backfill. The skip fires only on a positive answer from
the archive.

**The test had to assert a request NOT going out**, which is why the
decision was separated from the action at all. The archive upserts, so
the defect left no trace in any row -- `ISUNDB5` reads 288 rows for
2026-09-03 whether that day was fetched once or forty times, and any
assertion on stored data would have passed against the broken code.
`is_busy()` is the observable instead: `attempt_backfill` raises the
outstanding count synchronously before it asks, so a fetch is visible
the instant it is decided on and no reply is needed to see it.

Three sabotages, each watched going red:

    1  attempt_backfill ignores the decision   ->  the watched test fails
       (the other two stay green)
    2  pinned_worth_fetching ignores it        ->  the pinned test fails
       (the other two stay green)
    3  backfill_short_s widened to 23 hours    ->  the arithmetic test
       fails, AND so does the pre-existing
       a_finished_day_that_comes_back_short_says_so

**Sabotage 3 is the one worth keeping.** It was run to ask whether the
arithmetic test could fail at all, and it answered a second question
nobody had asked: the pre-existing short-day test went red with it, which
is the evidence that the skip and the complaint genuinely share one
measure. Intending to share code and having shared it look identical from
the outside.

**1 and 2 staying green under each other's sabotage is the other half.**
Two tests that both went red would have been one witness twice -- the
pinned path is a separate call site, and a skip that worked for the
watched station and not for pinned ones would look exactly like a working
fix from outside.

**What is still not asserted, stated rather than left to be assumed:**
that a day WITH a hole actually reaches the network. That branch fetches,
the suite does not touch the network, and the behaviour is unchanged by
this fix -- so what is asserted is the decision it takes, not the request
it then makes. Sabotage 1 did issue one real request from the test
binary, which is how the broken code behaves by definition; that was a
one-off under sabotage and is not what the committed suite does.

`friend class test_feed` already existed, so none of this needed new
public API. An earlier pass here made three members public to be
testable, which was a seam invented for a test beside a seam that was
already there; they are private again.

### 15.7.3 The same lens, pointed at every other request

*Derive the next lens from the last bug.* The backfill defect was **a
request spent without asking whether it was needed, where the answer was
already in hand**, so every other request site was read with that
question.

**Five of the six are correct, and the reason is the same for all of
them.** `observed` (today), `current`, `nowcast`, `hourly`, `radar` and
`extended` all go through `due()`, whose per-band freshness is also an
in-memory stamp -- so a launch re-fetches every one. That is right rather
than wrong: **their data CHANGES**, and a reader opening the app wants
what is true now. The backfill was different in kind, not in degree, and
this is the property that separates them: yesterday, once whole, cannot
change again. `fetch_places` is typed by the reader and
`discover_stations` follows a place they picked; both are asked for.

**One site does not check, and the document says it should.** Sec 14's
account of discovery states that *discovery runs again whenever the
coordinate moves*. The code does not compare anything: `begin()` calls
`locate_once()` on every launch, and every fix that arrives goes straight
to `discover_stations_at()`. The comparison is available at exactly the
moment the decision is made -- the new fix is in hand, and the store
holds every station's coordinates -- so "have I moved since the last
discovery?" is answerable without spending anything, which is the
backfill's shape precisely.

**Measured before it was reported, and the measurement shrank it.** The
first reading was "a discovery request per launch", which the device
refutes:

    run                  stations
    2026-08-27 20:47:09  3
    2026-09-03 14:01:49  10
    2026-09-04 09:46:53  10

**Three runs in eight days**, against an app launched far more often than
that -- three times on 2026-09-04 alone, of which one produced a run and
two did not. The reason is that a fix usually never arrives: the locator
is asked once, nothing waits for it, and indoors it times out. So the
per-launch cost is real only where fixes arrive reliably, and the live
cost on this device is negligible.

**Settled by the copyright holder 2026-09-04: only when the coordinate
actually moved.** The code was missing a guard the document assumed, so
sec 14's sentence stands and the code now matches it. Built in sec
15.7.4.

The measurement stays worth keeping: **it was not urgent**, and a report
claiming a request per launch would have made it sound so.

### 15.7.4 Discovering only when the coordinate moved

**The origin lives in the archive, not the INI.** The station table's own
comment already draws the line -- a record of what was FOUND rather than
a preference -- and where discovery ran is the same kind of fact. It also
has to travel with the list it describes: an origin that disagreed with
the archive beside it would decline a discovery that list needed. One
row, pinned to id 0, because there is exactly one last place discovery
ran.

**One kilometre, and the number comes from the fix rather than from the
stations.** The locator asks for `NonSatellitePositioningMethods` on
purpose (sec 14.3), so a cell-tower fix carries error of that order
itself. A tighter threshold would be tripped by the noise between two
readings taken without moving at all, which is the failure this exists to
stop -- and a gate defeated by its own input's error is worse than none,
because it looks like it is working.

**Never having discovered reads as MUST, not as has-not-moved.**
`moved_since_discovery` returns -1 for an empty store, and the gate tests
`moved >= 0.0 && moved < threshold` rather than `moved < threshold`. The
difference is a fresh install with an empty station list for ever, and
sabotage B below is that one character.

**The origin moves only when an ANSWER arrives**, never at dispatch.
Recording it on the way out would let one failed request suppress
discovery permanently -- worse than the waste it replaces, and silent,
since an empty station list looks exactly like a place with no stations
near it. A reply keeping zero stations still records: a coordinate with
genuinely nothing near it is a real answer, and re-asking it on every fix
is the waste this removes.

**Nothing needed a distance function before this.** `distance_km` on a
station is Weather Underground's own number, measured from the point THEY
were asked about -- a different question -- so `km_between` is the first
great-circle calculation in the tree rather than a second copy of one.

Four sabotages, each caught by exactly one test:

    A  the gate always discovers          ->  the unmoved test
    B  `moved < threshold`, so -1 declines ->  the first-fix test
    C  origin recorded at dispatch         ->  the answer-timing test
    D  the WINDOW calls the ungated one    ->  the window test only

**D is the one worth the section.** All three of the feed's tests stayed
GREEN under it. The window is the only caller of the gate, so a revert
there brings the defect straight back while every test of the gate itself
keeps passing -- *a correct function is not a working feature*, and
nothing in test_feed can see it. That test emits the locator's signal
directly, because what is under test is what the window does with an
answer and a headless run has no positioning source to give one.

**test_feed gained a blocked loopback proxy** for this, as test_window
already had. These tests assert on a request GOING OUT as well as on one
being declined, and a suite that fired at Weather Underground on every
run would be wrong whatever it was measuring -- this project scrapes a
key it is not licensed to have.

### 15.8 A cliff in the rain field that was weather, not a seam

**An empty result, recorded because an empty result is a measurement only
if its method is written down.** A steep edge in the rain field was
suspected of being the `nowcast`-to-`hourly` handover showing through.
It is not: the bands agree across the seam, and the edge is a front.

**The method, which answers any render-or-data question here.**
`forecast_pending` keeps `precip_chance` per band per `valid_utc`, so
the bands can be compared AT THE SAME INSTANTS -- which is the one
comparison that separates a seam from weather, since a seam is by
definition two bands disagreeing where they meet:

    select datetime(valid_utc,'unixepoch'),
           max(case when band=3 then precip_chance end) as nowcast,
           max(case when band=6 then precip_chance end) as hourly,
           max(case when band=4 then precip_chance end) as extended
    from forecast_pending group by valid_utc order by valid_utc;

Measured 2026-09-04, `nowcast` covering 11:15Z..18:15Z:

    valid_utc   nowcast  hourly  extended
    16:45          24
    17:00          38      70       31
    17:30          68
    18:00          70      70       31     <- nowcast ends 18:15Z
    19:00                  43       30

**Both bands read 70 at the handover.** Nothing steps. The edge is
chance climbing 24 to 71 in one hour, seen at fifteen-minute resolution
because that is what the fine band is for.

**And the render is faithful, checked as geometry rather than by eye.**
The plot gives about 760 px to its vertical range, so a 47-point rise
covers some 358 px of height across the 61 px an hour occupies. A
near-vertical edge is the correct drawing of that data, not an artifact.

**Why the guess was weak, which is the part worth keeping.** Two faults,
and neither was about rain:

- **It reasoned from pixel positions in a screenshot before getting a
  single number.** Estimating a time from an x-coordinate put the edge
  at 18:00 when the handover is at 18:15Z and the front is at 17:00Z --
  three different times, none of which the estimate could tell apart.
- **The corroboration was not corroboration.** "The temperature curve
  crosses smoothly, so if the rain edge were real both would show it"
  requires the two quantities to respond to the same thing. A rain front
  and an afternoon temperature do not, so the smooth temperature was
  never evidence about the rain -- it was one witness being asked about
  something it does not see.

**The disagreement that IS real, and is not a defect.** At 17:00Z
`nowcast` says 38 and `hourly` says 70, from the same provider about the
same instant, while they agree at 16:00Z and 18:00Z either side. That is
the hourly product calling the front an hour early, which is ordinary
forecast disagreement; the composite prefers the finer band there
anyway. Recorded so the next reader who notices it does not chase it
twice.

## 15.9 The test build was not parallel-safe, and the package build found it

**Found by running lintian for the first time**, which was itself a gap:
a package had been built and called correct on the strength of listing
its contents. The lint fix required a rebuild, the rebuild failed, and
the failure was not in the packaging at all.

### 15.9.1 One directory, twelve subprojects, and the same object names

`tests.pro` is `TEMPLATE = subdirs` whose members all live in `test/`,
so qmake writes every `Makefile.test_*` into ONE build tree -- and each
subproject compiled to the same object filenames in it. Measured in a
single build:

    moc_forecast.o   written 9 times
    series.o         written 4 times

by different targets, with different `-D` flags, into one directory.
Serially that is merely wasteful. Under `-j` it is a race, and
`dh_auto_test` runs `make -j`, so **the package build failed at random
with undefined moc symbols in whichever target lost.**

**The tell was that the target changed between runs** -- `test_layout`
and `test_interpolate` on one attempt, `test_providers` on the next --
which is what a race looks like and what a genuine missing dependency
does not.

**Controlled properly, and the first attempt at the control did not
count.** A serial build was run from clean and reported no errors after
five of twelve binaries, having been cut short when its parent was
killed; five of twelve with no failure is not a pass, it is an
unfinished measurement that reads exactly like one. Re-run detached to
completion:

    make -j12 tests-build   from clean  ->  12 link errors, target varies
    make -j1  tests-build   from clean  ->  12 of 12, no errors

**The fix is per-target object directories**, in `test_common.pri`, so
nothing is shared to race over. The name comes from the `.pro` file
rather than from `TARGET`, because every subproject includes the shared
file BEFORE setting `TARGET`, and they go under `obj/` rather than a
`test_*` name because `make test` globs `test_*` for binaries to run.

`moc_forecast.o` now exists twelve times in twelve directories rather
than once, written nine times. That is more compilation, and it is the
price of a build that does not fail at random.

### 15.9.2 What lintian found, and what it cost to fix

Five errors and a warning, all real:

- **`aliased-location` on all four systemd paths.** `dh_installsystemd`
  under compat 13 writes to `/lib/systemd/system`, which on a merged-/usr
  system is an aliased path -- the file lands somewhere dpkg does not
  consider the package to own.
- **`debian-changelog-has-wrong-day-of-week`: 2026-09-04 was a Friday**
  and the trailer said Thursday. **An identifier completed from memory
  rather than read** -- the same fault as citing a section number without
  opening the file, and the same remedy: `date -R`, in the command that
  writes it.

**Two attempts at the aliased path, and the first was wrong.** Compat 14
is the documented fix and is not available: the debhelper here provides
up to 13, so `dpkg-buildpackage` refused the build outright.

**That refusal was nearly read as a result.** lintian was run again
afterwards and reported the same five errors -- against the seven-hour-old
artifact still sitting in `build/deb`, because the build that would have
replaced it had aborted. The reading was going to be "the fix did not
work". What caught it was checking the artifact's timestamp. **A build
that fails leaves the previous package exactly where a successful one
puts it**, so the deb directory is cleared before a verifying rebuild
now.

The second attempt, `dh-sequence-movetousr`, is the mechanism that
exists for this transition and it fails rootless: `dh_movetousr` calls
`chown --reference`, and this package is `Rules-Requires-Root: no`.

**What works is not moving them at all.** This debhelper's
`dh_installsystemd` already knows `/usr/lib/systemd/system`, so the
units are installed there directly by `debian/bbq-predictor.install` and
found where they lie. Verified rather than assumed: the postinst still
enables and starts the timer, and `libqt6sql6-sqlite` is still declared.

**Remaining:** `initial-upload-closes-no-bugs`, which wants a bug
tracker this project has not got. `no-manual-page` is closed by sec
15.10.

## 15.10 The manual page, and checking it against the program

`packaging/bbq-predictor.1`, installed by `make install` and by the
package. It closes lintian's `no-manual-page`, which was the last real
gap that check found.

**The built-in `--help` documented eight options and the binary accepts
twenty-one.** That is the ordinary fate of a usage string: it is written
once, options accrete, and nobody re-reads it. So the page documents all
twenty-one and `--help` now points at it rather than pretending to be
complete.

**Two errors in the usage text, found only by reading it against the
code to write the page:**

- **It called `--station` "the pinned weather station".** The same
  collision sec 15.7 fixed in `settings.h`, still live in the one place
  a user would read it. It says WATCHED now.
- **The interpolation list ended on a stray separator and omitted
  `catmull`** -- seven modes are accepted and six were listed.

**No version number appears in the page.** `VERSION` is the single place
this project keeps one, and a second copy in a file nobody rebuilds is a
copy that goes stale silently -- the census problem from `code-style.md`
in miniature. The `.TH` third field carries the program name alone.

### 15.10.1 A page of countable claims, checked both ways

A manual page is almost entirely present-tense countable claims about
the tree, which is the shape most likely to rot. So the options are
compared against the source in BOTH directions, since each catches a
different fault:

    options in main.cpp     21
    options in the page     21
    in source, undocumented none    <- an option nobody can discover
    in page, not in source  none    <- an option that does not exist

**And the check was watched failing before it was believed.** Renaming
`--wind` to `--windy` in the page reported it missing from the
documentation AND invented in the page -- one edit, both directions,
which is what shows the two halves are really separate questions rather
than one asked twice. It is a gate now, not a thing somebody did once:
sec 15.10.2.

The page also states the `--fetch-once` exit codes, which nothing else
user-facing does: 0 every band, 3 partial but now is covered, 1 nothing
usable stored, 2 configuration. Those exist because the timer needs to
tell a quiet station from an outage (sec 15.7.1), and a person reading
`systemctl status` needs the same distinction.

## 15.11 The package installed, in a container, at last

**The gap this closes was named honestly for a day and then left open:**
the package built clean and linted clean and had never been installed
anywhere, so every claim about it rested on reading its contents. What
finally moved was noticing that `systemd-analyze verify` needs the
systemd PACKAGE and not systemd running -- and this machine has docker,
with a `debian:trixie` image already local, even though the account is
not in the docker group and `sg docker` is the way in.

Measured in a throwaway container, package installed with its real
dependencies:

    dpkg -s                     Status: install ok installed, 0.1.0-1
    systemd-analyze verify      exit 0, no complaints
    timers.target.wants/        bbq-predictor-fetch.timer ->
                                /usr/lib/systemd/system/...
    /etc/default/bbq-predictor  present, BBQ_STATION commented out
    bbq-predictor --version     bbq-predictor 0.1.0, copyright line

Four things that were argued for and are now shown:

- **The dependencies resolve**, `libqt6sql6-sqlite` included -- the one
  `dpkg-shlibdeps` could not see and that the archive cannot open
  without.
- **The units are valid.** `ExecCondition`, `SuccessExitStatus=3`,
  `DynamicUser`, `StateDirectory`, `RestrictAddressFamilies` and
  `SystemCallFilter` are all accepted rather than merely plausible.
- **The timer is enabled and the SERVICE is not**, which is what
  carrying no `[Install]` section was for. The symlink resolves to
  `/usr/lib/systemd/system`, so the aliased-location fix holds through
  installation and not only in the archive listing.
- **The installed binary runs.**

**The bare-container run first reported one complaint** --
`/usr/bin/bbq-predictor is not executable: No such file or directory`,
the units having been mounted without the package. That is the verifier
working, and it is also the reason the run was repeated with the package
installed: **an absence of other complaints means nothing while the
first one is still outstanding**, since a checker that stops early looks
exactly like a checker that found nothing else.

**The `ExecCondition` was exercised directly**, extracted from the unit
rather than retyped, so what ran is what ships:

    BBQ_STATION unset  ->  exit 78, and it says which file to set it in
    BBQ_STATION set    ->  exit 0

**What is still not shown, and will not be from here.** systemd never
executed the unit: skipping on a non-zero `ExecCondition` is documented
behaviour and the pieces are each verified, but the two have not been
seen to meet. Proving it needs systemd as pid 1, which in docker needs a
privileged container, and that is not a thing to start unasked for a
diagnostic. **The honest state is that every part is checked and the
whole has not run**, which is better than the previous state and is not
the same as installed and working on a real machine.

### 15.10.2 The comparison is a gate, because doing it once is doing it never

`tool/man_options.py`, run by `make style`. A comparison performed by
hand while writing the page is one that goes stale the next time
somebody adds a flag, and the page's whole failure mode is drifting
quietly from the program.

**It matches only literals actually TESTED as arguments** --
`option_value(arguments, ...)` and `arguments.contains(...)` -- rather
than every `"--x"` string in the file. A gate that fired on anything
shaped like a flag in a message would need an ignore list for its own
false findings, and a gate carrying one has been switched off by
instalments.

**The positive control lives inside the tool and runs on every
invocation.** It compares a synthetic source declaring `--real` against
a synthetic page documenting `--invented`, and requires BOTH directions
to be reported before it will look at the real files. A gate whose
failure mode is silence has to demonstrate it can speak, or its silence
means only that it ran; and provoking one direction would not do,
because a check that catches one and not the other reads exactly like
one that catches both.

Watched failing, three ways, each with its own exit:

    an option accepted but not in the page   ->  exit 1, names it
    an option documented but not accepted    ->  exit 1, names it
    the comparison itself broken             ->  exit 2, "the control
                                                 failed, so no result
                                                 below means anything"

**A fourth guard, for the failure this class actually dies of:** if the
source pattern matches nothing at all the tool exits 2 rather than
reporting a clean sweep. A regex that has stopped matching is not the
same thing as a program with no options, and the two are identical in
the output.

### 15.10.3 The retab proof refused a write, correctly

The new tool was written with four-space indentation and the style gate
wanted tabs. Converting leading whitespace is exactly the mechanical
change that *carries a proof*: `ast.dump` without attributes is
position-free and carries every string constant, so an identical dump
means neither the block structure nor any literal moved.

**It refused the first attempt.** The naive conversion rewrote leading
spaces on every line -- including the lines INSIDE the docstrings, which
are string content. That is a silent corruption of the tool's own
explanation of itself, and reading the diff would have shown a file that
looked entirely reasonable.

The conversion that passed uses `tokenize` to find the lines inside
multi-line strings and leaves them alone. **The proof is what made the
difference, not the care**: the first version was written with the same
attention and was wrong.

## 15.12 The client reads vibes.se first, and scrapes only when it is gone

**Decided by the holder 2026-10-22**, together with sec 15.5's answers:
month blocks, situ for the format, and the applet reading from vibes.se
with today's scraping kept as the fallback. **It must be persistent
before it falls back**, so that an outage of an hour or a week abroad
does not turn every client into a scraper at once, which is the thing
the server exists to prevent.

### 15.12.1 When to give up on the server

`src/server/policy.h` holds the rule as plain data and free functions,
the suite's usual shape for a decision only a reply could otherwise
reach. Three conditions at once, each guarding one way a client could
fall back wrongly:

- **At least 6 failures**, so a long window holding two is not enough.
- **Failures seen across 30 minutes**: the span from the first OBSERVED
  failure to the latest, never from the first failure to now. A phone
  that failed once on a plane and opens two days later has seen one
  failure, not two days of outage.
- **Another host answered over HTTPS during the outage**, so the
  network was up and the server was what was missing. Without this, a
  traveller with no connection would fall back the moment one returned.

Retries back off 1, 2 and then every 5 minutes, so a client that keeps
the app open has asked seven or eight times by the half hour. The
server is
still asked first on every round after the fallback starts, and one
success ends it. Each condition was sabotaged in turn and each is caught
by the case named for it.

**The first version of the suite passed one case for the wrong
reason.** The state uses 0 for "no outage", and the cases started their
clocks at 0, so the first failure vanished into the sentinel. Disabling
the window check should have failed the restart-storm case and did not;
every absolute time is now offset from a real epoch, and the same
sabotage fails it.

**The window was 6 hours and the holder cut it to 30 minutes** the same
day, as too long to go without data. The retry cap came down with it
from 15 minutes to 5, because a window of half an hour with retries
every quarter of an hour could not gather enough observed failures to
mean anything. The numbers are still defaults rather than measurements.

**Answering is not enough: a head over two hours old is a failure**
(holder, 2026-10-25). A publisher that stops leaves the daemon serving
its last files, and a daemon taken over can replay the last valid head
for ever. Either way every round was a success, so the client was
frozen on old bands with the fallback never coming. The staleness
instrument showed the age, and nothing recovered. Now such a round
fails, says how old the head is, and still applies it, since it is the
newest there is. It counts toward the rule above like any other
failure, so a short provider outage at the server, which keeps the last
head on purpose, changes nothing. Two hours is about 24 of the
publisher's five-minute rounds. `stale_head_s` in `src/server/policy.h`
holds it.

The feed test's fixture heads had a fixed date in September, which this
made stale. They are now stamped ten minutes before the run, as a
working publisher's are. A fourth fixture station has a head three
hours old: the round fails, names "3 hours old", and the band is still
shown. Removing the check fails that test, and moving the boundary from
`>` to `>=` fails the policy's unit test.

### 15.12.2 A purpose-built daemon, not a web server

**The holder ruled out a web server, 2026-10-22**: none on these
machines is trusted, one is too heavy for requests this simple, there is
no reverse proxy, and the point is a smaller attack surface. So the
published files are served by a daemon of this project's own, which
does one thing:

- **Plain TCP, a fixed 48-byte request, a prebuilt file in reply.** No
  HTTP, no TLS, no header parsing; a request of any other length, or
  one not complete within a few seconds, is closed. TCP rather than UDP
  because a public UDP server answering a small request with a large
  file is a ready-made amplifier for attacks on third parties, and the
  defences against that (address cookies, chunking, retransmission) are
  exactly the code this design is avoiding.
- **Nothing a client sends becomes a path.** The daemon loads the
  published files into memory at start and on reload, and a request is
  a lookup in that table. A station id that is not in it is answered
  "not served"; there is no filesystem access to steer.
- **It drops everything it can after binding**: starts as root only to
  bind 443, then confines itself to the published directory and runs
  as an unprivileged user. Connection counts are capped in total and
  per address.
- **Two ports, the holder's choice**: 7227 (B-B-Q on a phone keypad,
  absent from `/etc/services` -- which is not the same as unassigned)
  and 443, which crosses networks that block everything else.
- **And HTTPS on 443 as a third route**, also the holder's, in case a
  web server ever has to take that port. The publisher's tree is laid
  out so that any web server could serve it as it stands, and since
  the files are signed, a copy fetched over HTTPS is checked exactly as
  one from the daemon -- the transport is not what is trusted. So a
  client tries 7227, then the daemon's protocol on 443, then HTTPS on
  443, and remembers which route last worked so it starts there next
  time. Whichever is on 443, one of the last two finds it.
- **Started by sysvinit or OpenRC**, both of which the holder's machines
  use; the systemd units stay for hosts that have it. The fetcher and
  publisher run from cron.

**Integrity comes from signatures, because there is no TLS.** The
publisher signs every file with Ed25519 (monocypher, vendored as
fuzzypickles does), and the applet carries the public key. **The daemon
never holds the signing key**, so taking it over lets an attacker refuse
service but not forge a forecast. Nor freeze one: replaying the last
valid head for ever is caught at two hours (sec 15.12.1). A head file carries when it was
generated, and the applet refuses one older than what it holds, so a
replayed old file cannot roll a client back. What is not protected is
privacy: which station a client asks for is visible on the wire. The
data is public, and that was judged acceptable rather than overlooked.

**The applet still treats every byte as hostile**: a size cap before
reading, the signature checked before parsing, the decompressed size
declared and bounded before inflation, every count bounded, and a file
failing any check discarded whole in favour of what the store holds. The
parser is generated from the situ schema, so that its bounds come from
one description (sec 15.12.3), and the daemon's request parser and the
applet's file parser are both fuzzed.

**fuzznet was considered and does not fit**: it serves files only to
contacts that have exchanged keys, and its owner rejected serving any
peer that asks. The holder's word on it was that it has almost no
overlap with this project.

### 15.12.3 The format in situ, and why the parser waits

**`src/wire/bbq.situ` is the format's specification**, written with the
tree's situc (f9fa599) and compiling to C++. situ described all of it
once the draft took five changes, each marked SPEC CHANGE in the schema
with the compiler's own words, and each one a better format regardless:

- **A `u32` length before each compressed blob.** Nothing reports where
  a zlib stream ends, so in a head file nothing after the first band
  could be located without inflating it. With the length, any reader
  can skip a band, and can refuse a blob longer than the file before
  zlib sees it.
- **`present` before `rows`** in the inflated stream, since bit fields
  cannot follow a variable-length member.
- **A count before each optional column**, because "one value per set
  bit" needs a popcount, which situ's expressions lack. The count must
  equal the popcount -- a caller check, and a cheap corruption check.
- **One row cap, 44640**; the head's 4096 is the caller's.
- **The trailer is an Ed25519 signature** situ describes as a region
  over exactly the bytes it covers. Verifying it stays the caller's,
  by situ's design: key handling is not a layout compiler's.

What situ cannot state stays the caller's: the `[A-Z0-9]` class, index
months sorted without duplicates, provider runs summing to the row
count, samples inside their month and ascending, zero padding bits.

**The client parser is generated from it, through calls situ has made
safe for untrusted input.** At f9fa599 the generated `validate()` read
past the end of a hostile buffer -- a heap overflow in `situ_get_le32`
reached from a generated `extent()`, reproduced here under
AddressSanitizer -- and truncated element runs passed validation. A
parser that can be made to read out of bounds is the one thing a format
for thousands of anonymous clients cannot ship, so that and four smaller
defects went to situ through its inbox (20261022T1621Z) rather than
being worked around here. situ fixed validate, check and the accessors
by 56dcad1, which the reader was first generated from, and `framed()`
and `required()` by b186326, vendored since 2026-10-23
(`src/wire/vendor/README.md` has what was measured). The reader still
calls only the first three, because nothing here fuzzes the other two.

**Vendored at 217ba65 since 2026-10-24, where all but one of the
reported faults are fixed.** `check()` enforces `max 0` on a trailing
run after a dynamic member -- measured: with the reader's own length
check disabled, the trailing-byte test fails at b186326 and passes at
217ba65 -- and a run of varints is generated as one, `[max]` on a
varint in a variant arm compiles, and three ways `required()` called a
short message complete are fixed (situ's inbox reply 20261023T1730Z,
recorded here and deleted there; its b78119f). The one left open at
217ba65, `framed()` on a struct holding a nested variable struct
reporting completeness once the fixed prefix arrives (situ's 26.684),
is fixed in situ since 1e81500 and c10c83a. Its decision record says
so, though situ's `project.md` heading still read "Open" on 2026-10-26.
**Vendored at 601fa96 since 2026-10-26.** The new header differs only
inside `framed()` and `required()`: with those cut from both versions,
everything else is line for line the same. So the take changed nothing
the reader runs, and `src/wire/vendor/README.md` has the measurements.
`fuzz-wire` still refuses a call to either. **And they are not sound
yet:** fuzzing them under `make fuzz-wire FUZZ_FRAMING=1` found, within
five minutes, `month_body::required()` calling 95 bytes complete at 82,
then calling those 82 truncated and asking for 87. With month_body left
out, `head_body` did the same on 13 bytes, complete at 10 and then
truncated asking for 11, so it is not one struct's fault. Both were
sent to situ with their inputs (its inbox, 20261026T1249Z and T1317Z). situ
recorded both as its 26.693 and agrees the fault is real: `need` must
never fall as `have` rises (its reply 20261026T1455Z, recorded here and
deleted). **It corrected one of the case's four invariants**, that the
`need` bytes alone answer complete with the same `need`. situ says that
is not its contract: `required()` gives a lower bound that can rise as
bytes arrive, and all six of its own prefix-swept shapes break it. The
other three are its contract, and it quotes them verbatim. Three shapes
it guessed at did not reproduce the fall, so it asked for this schema;
the reply gives the path and the commit to pin it to (situ's inbox,
20261026T1557Z). situ reproduced it from the schema on its first run
(its f72850a), and it is worse than reported. `head_body` given 10
bytes says truncated and needs 11, and given 11 says complete at 10. A
caller told complete stops reading. The cause is two numbers from
different sources: the size floor of 11 comes from `station_id`'s
`[min = 1]` constraint, while the total comes from the unvalidated
bytes, which say length 0. On our question, situ says `ok` at `need = n`
cannot mean exactly `n` bytes while `n` comes from unvalidated lengths:
`validate()` alone speaks for the whole message.

**situ fixed 26.693, and the fix was not taken** (2026-10-28). situ's
2025f69 took the size floor out of `required`, and at 97d1343 both of
our 26.693 inputs pass where they trap at 601fa96. But five minutes of
`FUZZ_FRAMING=1` at 97d1343 found `stations_body::required()` on a
buffer shorter than 10 bytes reading the count at offset 8. ASan calls
it a heap-buffer-overflow. The same calls at 601fa96 answer truncated,
need 10, clean. The floor was unsound as a claim about the message but
sound as a bounds guard, and the fix removed both. Sent to situ (its
inbox, 20261028T2255Z); vendored stays 601fa96. Apart from
`framed()`/`required()`, 97d1343's header differed only in spelling
(`::situ::` and `this->` qualification, `raw()` named through its base,
and `band_` for the `band` alias).

situ answered 2026-10-29 (its inbox message 20261029T0211Z, recorded
here and deleted). The regression is fixed at its a176c43: the bounds
guard goes back above the counted-run branch, where C had always
emitted it. C++, Rust and Python had emitted it after a branch that
`continue`s, and only C++ was unsafe, because only its accessors are
not lax. The same lens found four more faults in `required`. 26.724: a
counted run credited unreached elements with a constraint-derived
size, so `need` fell, in a conformant schema. 26.726: varint and
delimiter branches answered `have + 1` and dropped the walk's own total.
26.729: a struct holding a `tlv` region was framed at its fixed length,
so `required` called every input complete at 0. situ says the four
invariants found all five. It still does not take the third, that the
`need` bytes answer the same need, as its contract; that is its
holder's call.

**situ 1605cd8 was not taken either** (2026-10-29). Our 26.693 inputs
and the short `stations_body` case pass there, and the default fuzz ran
2.7M inputs in 300 s, clean. But five minutes of the framing case found
`index_body::required()` calling a 104-byte message, with two 42-byte
entries, complete at 62, one entry short, for every prefix up to the
last byte. The whole input validates, so the message is exactly 104.
It is not a regression: 601fa96 answers the same 62. The earlier runs
never reached it. Sent to situ with the input (its inbox,
20261029T0315Z).

**Vendored at situ 714ac3c since 2026-10-29**, and the framing case is
on by default. situ's reply (its message 20261029T0421Z to this inbox,
recorded here and deleted) traced `index_body` to a counted run of
fixed-size structs framed as one struct: each of its four emitters
delegated to the nested struct's own `required`, and the guards that
should have stopped it excluded fixed-size elements on purpose, so the
shape fell past all of them. One predicate decides it now, and such a
run is framed as `count * size`. It also fixed a pad clamped to what
had arrived (26.730) and C reading a `uvar v[remaining]` as empty
(26.733), and added its own cross-backend framing witness. Here: the
index_body input traps the case at 601fa96 and passes at 714ac3c, in
the tree's own target with no flag; the case ran 3.68M inputs in 301 s
clean, the other cases 1.79M, and `make check` passes. Outside
`framed()` and `required()` the header changed only in spelling, so
nothing the reader runs changed. `src/wire/vendor/README.md` has the
measurements. `FUZZ_FRAMING` is gone: it existed to keep a known situ
fault from failing every run, and there is none left to keep out.

**Regenerated at situ 1.01 (c7271a54) on 2026-12-11**, as situ's inbox
message of that day asked; its `CHANGELOG.md` says what each change
does. The runtime's `situ.h` gained `SITU_RUNTIME_ABI`, which the header
checks, so a stale installed `situ.h` on the include path is a named
error rather than a dozen type errors. None of the changelog's changed
readings touch this schema: it has no floats, odd-width integers,
packed decimals, `at`, tagged items or sealed regions. Its one covered
region is `bbq_file.signature`'s, which a packed image had summed short
(situ's 26.1419); situ says the generated C++ was right, and only an
image read by a walker is to be packed again. This tree has none. **One thing went:** the five bodies -- `head_body`,
`index_body`, `month_body`, `stations_body` and `columns` -- end where
their frame does, and 1.01 generates no `framed()` or `required()` for
them, their extent being the caller's to know. The reader never called
either, so only `fuzz-wire` noticed; it now holds the framing contract
for the six that still frame themselves and are of no fixed size,
`bbq_file` and the nested ones the bodies' framers used to reach.

The case's third check was rewritten to situ's contract: never
backwards, asked of one byte fewer and of the frame the answer named.
Asked only of one byte fewer, it missed 26.693 entirely, which a run
against the unfixed header showed. The reader still calls neither
function, and `fuzz-wire` still refuses a call to either: the case
proves them sound for a later reader, not needed by this one. The
reader keeps its exact-length checks, which also refuse padded varints
that no cap can.

**The five minor items in that report, as of situ bb79c61** (situ's
inbox reply 20261025T1021Z, recorded here and deleted). Fixed in situ's
9f69185: the `max_size` misuse now gets a diagnostic naming the form
`max_size(X, n)`, and an enum member is accepted in `when`. Withdrawn:
"every diagnostic prints twice" was ours. The evaluation ran `map` and
`build` on one shell line, and each printed the error once. Two more
reproduced, with schemas sent back (situ's inbox, 20261025T1219Z), and
both fixed at situ 601fa96, rerun here 2026-10-26:
- a `ratio_bounded(1001, 1000) + 20` codec gave a size in bits, with
  `explain` agreeing, so "explain gives bytes" was also wrong. It is
  whole bytes, rounded up, since 1976e1f;
- `explain` blamed a member after a non-seekable coded region on a
  generic dynamic member, while every generator says its offset cannot
  be resolved. Since 45b6df8 it names the coded region and the
  remedies. It still lists the member's access as `Random`, which was
  reported back (situ's inbox, 20261026T1117Z).
None of it touches the vendored reader, which has a length before every
blob.

Neither the C++ builder nor any backend writes a signed file, so the
publisher writes the format by hand whatever happens.

**The daemon is unaffected**: it never parses a published file, only
its own 48-byte request (`src/serve/serve_core.c`), which is hand-written
C, tested, and fuzzed by `make fuzz-serve`.

### 15.12.4 The publisher, and what the client must do with a head

`--fetch-once --publish DIR --signing-key FILE` publishes after every
round (`src/publish/`); `--generate-signing-key FILE` makes the key and
prints the public half the applet is built with. Desktop and server
only: nothing publishes from a phone, and getrandom() is not in bionic
before API 28.

- **A month is re-encoded only when its row count, first or last
  reading, or a column's total differs from when its file was
  written**, which the store answers with one grouped query; the
  previous index is read back and its signature checked first, and
  anything wrong with it costs a full re-encode. The totals came
  2026-12-21: a day fetched again in tenths (sec 12.13.4) has as many
  rows at the same times, so a past month never changed and no client
  got the tenths. They are kept in the publisher's archive
  (`published/<station>`) beside the file's digest, since the index has
  no field for them; an archive with none encodes every month once.
  They took a round over 157,515 rows from 189 to 278 ms.
- **Unchanged bytes are not rewritten**, so an unchanged month keeps its
  inode and its signature, which is what lets the daemon answer a client
  "unchanged". Encoding and Ed25519 are both deterministic, so this
  holds without bookkeeping.
- **The head is stamped with its newest band's FETCH time**, not the
  publish time. The stamp is for refusing a head older than one already
  held, which the fetch time does equally well, and a publish-time stamp
  made identical bands differ on every run -- the suite's same-bytes
  case found it.
- **A round where no band arrived keeps the last head.** One where SOME
  arrived publishes those alone, so **the client must keep a band a new
  head omits**, under that band's old fetch time, and let the staleness
  instrument judge it (sec 2.4). Carrying old bands forward on the
  server instead would put a fetch the server did not make this round
  into a file stamped by it.
- **The manifest is written last** and always, since it is the daemon's
  signal to reload; every file is written aside and renamed.
- **A month the client refuses is reported, not failed** (holder's
  choice, 2026-10-25). A month that fails its size, digest or signature
  check, or never arrives, is named by `months_refused` as
  `YYYY-MM: why`: fetch-once prints a `server month refused` line, and
  the GUI logs a warning. The status line stays clear and the server is
  not counted down, since a publish landing between the index and the
  month refuses one that the next round cures. A month refused every
  round is a damaged file on the server, and these two places are where
  that shows. Until then the refusal was a bare `continue`, and the
  month was fetched again every round without anyone knowing.
- **A head that does not verify fails the round** (since 2026-10-25),
  as a manifest or an index that does not verify already did. It was
  dropped without a word and the round counted as a success. So the
  server stayed healthy and scraping stayed off while the bands went
  stale: nothing said why, and nothing ever fell back to the providers.
  The test publishes a station whose manifest and index are the
  server's and whose head is signed by another key. Against the old
  code it counted no failure. A stored head that no longer verifies on
  an offline launch, after a key change, is simply not shown.
- **A month is held only once the archive has every row** (since
  2026-10-25). The count `record_observations` returns was discarded,
  so a month the archive refused (disk full, a busy database) was
  marked held anyway. A held month is asked for again only when its
  digest changes, which for a past month is seldom, so those rows were
  lost.
  That is sec 12.13.2's fault, in the path written after it: the scrape
  had been wired to check the count, and the server path never was. A
  shortfall now goes through the same `note_partial_store`, onto the
  status line, since a full archive is the reader's to fix and not the
  server's. The store's three transactions also stopped trusting
  `commit()`. A failed commit counted rows that were never stored, and
  SQLite leaves the transaction open after one, so every later write
  went into a transaction this process never committed. They roll back
  and report zero now. The count path is tested, with an archive whose
  trigger refuses every insert. The commit path is not: under WAL a busy
  writer fails the insert rather than the commit, so no test here can
  provoke one.

**Measured end to end, 2026-10-22**, from one real fetch against a copy
of the desktop archive: 3,108 ISTOCK877 observations published as three
months in 8,031 bytes, 2.6 bytes a row against sec 15.5's estimate of
2.5. Served by `bbq-predictor-serve` and fetched by a Python client
using its own Ed25519 and BLAKE2b, every signature and digest verified,
and a month asked for again with its signature held came back
"unchanged". A second publish rewrote only the head. In that second
round, a minute after the first, all four WU bands failed on HTTP 404
from the key page: the scraping fragility this server exists to absorb,
observed while building it.

### 15.12.5 Deploying it without systemd, and with it

**Two packages, because the applet's must never open a port.** Installing
`bbq-predictor` for the window gets the applet and nothing scheduled;
`bbq-predictor-server` has the publisher, the fetch timer and cron entry
that run it, the daemon, its init script, its systemd unit and both
accounts (sec 15.13 moved the round there). The server is registered for
boot but **not started on install**: 443 may belong to something else,
and until the publisher has run there is nothing to serve.

**One fetch command, two schedulers.** `packaging/fetch` is what the
systemd timer and `packaging/cron/bbq-predictor` both run, reading
`/etc/default/bbq-predictor`; the cron line skips itself where
`/run/systemd/system` exists, so a host never fetches twice. Quiet when
no station is set, because under cron an error is a mail every five
minutes; `flock -n` refuses a second round while one runs. The round's
report goes to syslog through `logger`. `tool/man_options.py` now reads
the wrapper's `set --` lines as a caller, continuation lines joined --
its first version missed `--signing-key` on a continuation, and a
renamed option sailed through until the sabotage showed it.

**One LSB script for sysvinit and for OpenRC on Devuan**, with a native
`openrc-run` script for OpenRC hosts without LSB support. Accounts come
from sysusers.d, which Devuan satisfies with opensysusers.

**Measured in containers, 2026-10-22:**

- **Debian trixie, the package and its LSB script.** The account is
  made, the rc links registered, and started as root without `--user`
  the daemon refuses with 2. Through the script it runs as
  `bbq-predictor-serve` with no capabilities and NoNewPrivs; its `/` is
  the published tree and all it can see there is what was published;
  it serves on 7227 and 443 and stops cleanly. This is the first run of
  the root path at all -- the chroot and the drop -- since nothing on
  the desk runs as root.
- **Devuan excalibur, the same package under OpenRC**: `rc-service`
  runs the LSB script, with the same confinement and answers.
- **Alpine, the native OpenRC script**, the daemon built there under
  musl with no warnings.
- **The wrapper**, against a stub: quiet unconfigured, publish options
  added only when a publish directory is set, and a second round
  refused while the first holds the lock.

**Two traps the containers set, worth knowing before the next test.**
A process the script started looked alive after `stop` because the
test's own shell was PID 1 and never reaped it -- a zombie, which
`--init` cleared; and `/proc/<pid>/root` reads empty without
`SYS_PTRACE`, which is no evidence about a chroot either way.

**A real boot, since 2026-10-23: `make check-boot`.** The scripts above
were run by hand; this boots them. The package in `DEB_DIR` is installed
into Devuan excalibur twice, beside sysvinit and beside OpenRC
(`test/boot/bake.sh`), and each image is booted in a hull vm whose PID 1
is the image's own init (hull's `(init ...)`, hull at 1fa1331).
`test/boot/payload.sh` starts nothing; it checks what init did: the
daemon started by init with init its parent, running as
bbq-predictor-serve with no capabilities and NoNewPrivs, chrooted, on
7227 and 443, answering "not served" for an unpublished station and
recording it as demand; cron running with the round in `/etc/cron.d`;
and a way for shutdown to stop it, a K link or OpenRC's runlevel. 0.1.0-6
passed all of it under both. Sabotaged by baking with the script's links
removed (`update-rc.d disable`, `rc-update del`): both boots failed,
"init did not start the daemon", under each bake below.

The image carries ifupdown for `lo`: hull leaves raising it to the image's
own init, and the test asks the daemon over it (2026-12-20).

It is outside `check`, since it needs KVM, hull and the network -- not
docker, and not root, since hull builds the image too.

**The payload waits for what init starts, up to 120 s each.** The first
version checked cron at once after seeing the daemon, and under OpenRC
reported cron not running: measured in the image, sysinit took 20 s on a
host at load 160, and the default runlevel then started the daemon and
cron a second apart. A boot test that races the boot measures the host.
It also checks that `/var/lib/bbq-predictor`, its tree and the demand
file are the publisher's as the booted system sees them. The bake
asserts the same inside its build step, along with the demand file
being empty, and was the only check until hull a1b6dd2 (2026-10-25).
Before that, a vm showed every file as root's: hull's f82403d gave the
qemu engine the owners, but `hull run` of a stored image never passed
them, which this test found at f82403d and hull fixed the same night.
On a host with no `/etc/subuid` range hull still shows root, and the
check fails there. It needs hull at a1b6dd2 or later; run with
`HULL=` pointing at such a build. Unset, `HULL` is `hull` on `PATH`.
hull 55f2beb (2026-10-27) gives a chroot machine its own NATed network
when its spec names none, rather than the host's. `bake.sh`'s steps
already say `(network true)`, and the boots are vms, so nothing changes
here (hull's notice, inbox 20261027T1808Z, recorded and deleted).
**The two images it tags, `bbq-boot-sysvinit` and `bbq-boot-openrc`,
are not worth keeping between runs** (asked by the claude-guidelines
session for the holder, inbox 20261119T1346Z): every `make check-boot`
rebakes both from the package in hand and retags them, so a kept tag
holds only the last package booted. So `hull tag -d` both; the next
run costs a fresh bake, minutes with the network. Whether hull's
week-long cache of the init step survives a `gc` once the tags are gone
is hull's behaviour and was not measured here. Not done from the
2026-11-24 session, whose permission check refused the untag: the
holder runs it, as they run `hull gc`.
Until 2026-10-25 it defaulted to a sibling checkout's build, a path
nobody without that checkout has, and the holder set that a project
builds and checks from its own files.

One thing it cannot see: a round. Fetching is not booted here; the
containers above run one.

**The bake was docker's for its first day, because a hull build step
had no `/dev/null`.** The first `>/dev/null` made a regular file, and
it was committed. Found because the postinst's
`getent passwd bbq-predictor >/dev/null` wrote a passwd line into it and
`install /dev/null .../demand` copied it: a 91-byte "empty" demand file
that read as this package's bug. Reported to hull (inbox
20261023T1630Z); `hull commit --tar` of docker's export carries the
owners, so nothing here waited on it. **hull fixed it in db523fc** (its
reply 20261023T1714Z, recorded here and deleted there): a machine's
`/dev` is a tmpfs of its own with the host's devices bound in, and
nothing written there reaches the built tree. Its reply also settles
the owners: a vm not giving back the manifest's owners is a gap, not a
design. It was closed in a1b6dd2, above.
With the fix in hull's build, `bake.sh` went back to `hull build`
(hull at 6f223d9): docker is gone from the test's needs, and hull caches
the init layer, so a run re-bakes only when the package changed.

### 15.12.6 The applet reads it

**Off until a key is built in.** `bbq_server_built_in_key()` in
`src/server/transport.cpp` is empty until the holder makes the
publishing key and gives its public half; `server/public_key` in the
settings file overrides it for anybody running their own publisher.
With no key the applet is exactly what it was. The window and the
Android service turn the server on; the command line's `--fetch-once`
never does, since it is what the publisher runs.

**A round** asks for the manifest, the station's index and its head in
one pipelined exchange (`src/server/transport.cpp`, routes 7227, then
the daemon on 443, then HTTPS on 443, starting from the one that last
answered). The head's bands replace their own and no other, so a band
a head omits keeps the copy held under its older fetch time. Then the
months the archive lacks or holds older, newest first, twelve a round,
each checked against the index's digest as well as its own signature --
so a validly signed month that is not the one the index names is
refused. Rows go into the store under the provider each came from.
The last head is kept in the store and applied at launch, so an
offline start shows the forecast it last had.

**When the server does not answer**, the policy of sec 15.12.1 counts
it; the keyless bands (MET, Open-Meteo) are still fetched directly,
which is not scraping and keeps the graph alive; and a HEAD request to
api.open-meteo.com supplies the "network was up" the policy needs,
whether or not a geocode is known. Only when the policy says so are the
providers asked, and the server is still asked first on every round.
**A station the manifest does not list is not an outage**: it goes to
the providers at once, and the server is not counted as failing.

**The reader** (`src/wire/read.cpp`) parses with situ's generated code
at 217ba65 -- validate, check and accessors only -- after a size cap
and the signature, and checks every rule situ cannot state. Two of
those rules are there because situ's own guard failed before 217ba65:
its `trailing()` reported no trailing bytes with one present, so every
body and column stream is held to the exact length its decoded content
implies, which also refuses padded varints. `make fuzz-wire` fuzzes the parser
directly, bypassing the signature, seeded from real bodies: 1.46
million inputs in five minutes, no report.

**Tested** by `test_wire` (every rule, one case each), `test_server_client`
(the routes against the real daemon loop and a refused port, a silent
one, a captive portal, an impostor in the daemon's own shape, a web
server and an oversized body) and `test_feed_server` (the feed against
the daemon end to end, hermetic: loopback direct, everything else into
a dead proxy). Every check was sabotaged in turn; four the first cases
did not catch -- the magic bytes, the padding bit, the month digest, the
held months -- each got a case that does, except the padding bit, which
the count and the length already hold.

**Three things the building found.** Two source files called
`client.cpp` (`src/wu/` and `src/server/`) built to one `client.o` in
qmake's flat object directory and the second silently replaced the
first; the server's became `transport.cpp`. On loopback an oversized
HTTPS body arrived whole before the streaming cap could abort it, so
the cap is enforced on what arrived as well. And a 290 ms bound on a
300 ms coarse QTimer failed about one run in two, since such a timer may
fire 5% early.

### 15.12.7 vibes.se's publisher, and the key the applet is built with

**The key is built in since 2026-11-24**:
`178780131e88222c624fd675627022aedfb0117f7cb5b2186e9d072090507734`,
in `bbq_server_built_in_key()`. It came by the holder's request through
another session (inbox 20261124T0145Z), made with
`--generate-signing-key` on dl180g6-01 as `bbq-predictor`, the private
half never leaving it. A key that verifies nothing would cost only a
fallback to the providers (the comment at the function says why), and
this one does verify: **the first head, published 04:10 on 2026-11-24
by 0.1.0-8 with `BBQ_GEOCODE` set**, was fetched from 10.0.0.11:7227
with the daemon's own request (kind 3, station ISTOCK877). It arrived
as 1437 bytes with the sha256 the publishing host reported
(08c03605...), and its last 64 bytes verified as an Ed25519 signature
over the rest under this key, with Python's `cryptography` rather than
the project's own Monocypher. The same copy with one bit flipped was
refused, so the check was not vacuous (inbox 20261124T0311Z).
Still not seen: the applet itself taking a round from that server. A
`--shot` aimed at it with a scratch config recorded no server state,
which looked like the shot ending first. **It was not: the path
could not succeed.** Asked by hand, the daemon answered the manifest
(84 bytes), NOT_SERVED for the index, and the head. The publisher wrote
a station's index only once it held an observed month, and the manifest
lists only stations with an index, so the client read ISTOCK877 as not
served, went to the providers, and never looked at the head with its
forecast in it. It is the same first-night gap as the geocode below,
one layer up: a server whose station has not reported serves nothing.
The publisher now writes the index once with no months
(`a_station_with_no_observations_is_served_its_forecast`, which fails
with the old condition). The wire format, the daemon and the client
already took a count of zero. Seen on the host at 12:25 under 0.1.0-9:
ISTOCK877/index written (94 bytes) and the manifest grown to list it.
**And the applet then took a round from it**, 2026-11-24 17:50: a
`--shot` with a scratch config naming only `10.0.0.11:7227` and station
ISTOCK877 stored the head (`head/ISTOCK877`, 1362 bytes), the three
month files (`server_month` 3) and 7469 observations, the server's
count to the row, and drew the forecast from the head's bands, where
the same test before the fix had drawn "No forecast data yet". The
station's own bands were missing, ISTOCK877 being silent.

**Importing an applet's archive into the server's** (asked 2026-11-24,
to seed -01 with the Fold's two months) needs no tool of its own: the
observation table is the whole of what is published, its primary key
(station, valid_utc) makes `INSERT OR IGNORE` the merge, and the
publisher writes every month `observation_months` returns that its
last index does not already describe, in the next round, unbounded.
The verification and reliability sums are not published and describe
the forecasts that one client saw, so they stay behind, and so does
`forecast_pending`, which would only be scored against the imported
rows into those same unpublished sums. Done as `bbq-predictor`, under
the round's own lock so a cron round cannot interleave:

    cd /var/lib/bbq-predictor
    flock .fetch.lock sqlite3 history.sqlite \
        ".backup history.sqlite.pre-import" \
        "ATTACH 'fold.sqlite' AS f" \
        "INSERT OR IGNORE INTO observation (station, valid_utc, duration_s,
             temperature, precip_rate, wind_kph, provider)
         SELECT station, valid_utc, duration_s, temperature, precip_rate,
             wind_kph, provider FROM f.observation" \
        "DETACH f"

Tried on copies the same day: the Fold's 7293 ISTOCK877 rows merged
with this machine's 2886 came to 7469, integrity ok, and one publisher
round over the result wrote 2026-08, -09 and -10 and a new index by
itself. This machine's archive holds rows the Fold's lacks, so both are
worth importing. **Done on -01 the same day**, by this method, from both
archives (11037 rows from the Fold, 1380 from this machine). Fetched back
from 10.0.0.11:7227 afterwards, the manifest, index, head and the three
months all verified under the built-in key, the months the same sizes
the trial on copies wrote (3594, 9282 and 5064 bytes, index 220), and
2026-11 answered not served, there being no rows for it.
Both schemas were `user_version` 2 with the same observation table
when this was written; check that first, since a later migration
would make the column list the thing to re-read.

**ISTOCK877 has reported nothing since 2026-10-28 22:09.** The Fold's
archive and this machine's both end at that same minute, from two
clients fetching independently, and the station still answered 204 at
noon on 2026-11-24. So the server is watching a station that has been
silent for four weeks; which station to watch instead is the holder's.
**Not a ban**: at 14:40 the same scraped key fetched ISUNDB5, IJOHAN69,
IENSKE4 and ILIDIN21 whole (two days of five-minute rows to the last
quarter hour, current reading included) while ISTOCK877 alone answered
204. A block would refuse the key or the address for every station,
with a 401, 403 or 429, not a 204 for one. The nearest live one on the
September station list is IJOHAN69, 3.0 km.

**How that server is set up**, by the holder: 0.1.0-7 on dl180g6-01,
Devuan excalibur under sysvinit, cron every five minutes,
`BBQ_STATION=ISTOCK877`. The daemon listens on 7227 only, since
lighttpd owns 443 there. So the default route `vibes.se:443` (the daemon
protocol on 443) reaches lighttpd once vibes.se points at that host; it
fails there as any non-daemon answer does and the client moves on to the
https route. **Kept, settled 2026-11-24 by measuring what it costs.**
vibes.se:443 refused at once that day, and nothing listened on -01's
443 yet. A local `openssl s_server` sent the daemon's 48-byte request
closed the connection in 8 ms without a byte, and the client fails a
route on `disconnected` as on an error, not at its deadline
(`transport.cpp`). So the route costs milliseconds wherever 443 is not
the daemon, and is the one that gets through a network that allows
only 443 wherever it is.

**A fresh server with a quiet station published nothing.** Its first
round, 02:45, met HTTP 204 from ISTOCK877 overnight, so no coordinate
was derived and the forecast bands were never asked (fetch-once says
so, and exits 1). The coordinate is remembered once the station has
reported, so this is a first-start gap, but it cost the server its
first night. `BBQ_GEOCODE` in `/etc/default/bbq-predictor` now passes
`--geocode` to the round, so the forecast is published whatever the
station is doing. Measured the same night: with it set, the 04:10 round
published a head while the station still answered 204.

## 15.13 The publisher is its own program, with no Gui

**Asked by the copyright holder 2026-10-22: the publisher runs on a
headless server, and it must not depend on the desktop.** Until then it
was the applet's `--publish`, one binary linking Widgets, Gui and
Positioning, so a server installed the desktop's libraries for a program
that never opened a window there.

**Split at the module boundary, not rewritten.** `nm -uC` over the
publisher's objects found 285 Qt symbols across about fifty classes --
QString, QDateTime and QTimeZone, the event loop and signals, QtNetwork's
TLS, QtSql -- so a stand-in for "the few calls it makes" would have been
a partial copy of QtCore. A Qt-free core on libcurl, sqlite3 and a
vendored JSON parser was sized (about 10,000 lines to move) and set
aside: the applet still scrapes when the server is gone, so it would
have meant two scrapers to keep in step, or moving the applet onto the
same core as well. The holder settled it: remove the Gui parts, share
the core parts that still use Qt's core. Nothing the publisher compiles
included a Gui header, which the test projects had already shown by
building the feed with `QT -= gui`.

- **`core.pri`** holds every source that draws nothing -- the providers,
  the store, the feed, the published format -- and the build settings
  both programs need. `bbq-predictor.pro` includes it and adds the
  window; `bbq-predictor-publish.pro` includes it and adds the signing
  and the encoder, with `QT -= gui`. Each builds in its own directory,
  since qmake writes one flat object directory per project: the
  `client.o` collision of sec 15.12.6, one level up.
- **`bbq-predictor-publish`** is `src/publish/main.cpp`: the round the
  applet's `--fetch-once` runs, with the publish riding on it as before.
  `--dir` and `--signing-key` are both required, the key is loaded before
  anything is fetched, and it keeps the applet's application name so
  QSettings and the default archive path are the applet's. It links
  QtCore, QtNetwork and QtSql, 497 KB; `make check-publish-libraries`
  reads its ELF header and fails on Gui, Widgets, Positioning, OpenGL or
  DBus, and also fails if Core is absent, so an unreadable header cannot
  pass.
- **The applet refuses `--publish`, `--signing-key` and
  `--generate-signing-key` by name.** It ignores options it does not
  know, so a command line written for the old `--publish` fetched and
  published nothing -- found when such a line, with nothing else on it,
  opened the window. Refused from raw argv before any application
  object exists.
- **The five-minute round moved to `bbq-predictor-server`**: the
  wrapper, the timer and its service, the cron line,
  `/etc/default/bbq-predictor` and the `bbq-predictor` account, with
  `Breaks`/`Replaces: bbq-predictor (<< 0.1.0-2)`. It was described as
  the fetching half of the server from the start (sec 15.6), and with
  publishing gone from the applet it had nothing left to do in the
  applet's package. The wrapper always publishes now, defaulting the
  tree and the key under the state directory; a station with no key is
  a misconfiguration and the publisher says so before fetching. The
  `QT_QPA_PLATFORM=offscreen` the wrapper and the unit carried is gone:
  it was there because a QApplication was built before arguments were
  read, which sec 16.70.1 had already ended for `--fetch-once`. The
  units cite `bbq-predictor-publish(1)` rather than this file, which the
  server package does not ship.

**Measured.** A real round from the built publisher with `DISPLAY` and
`WAYLAND_DISPLAY` unset, against ISTOCK877: six bands, a month, its
index, the head and the manifest written, exit 3 because WU's history
endpoint was five hours behind the station -- the ordinary partial case.
`test_publisher` drives both built programs: no tree or no key refuses
and creates nothing; a key others can read is refused with the archive
never opened; a key is made 0600 and never overwritten; the applet
refuses all three moved options and writes nothing. Two sabotages --
the applet's refusal disabled, and a bad key let through into the round
-- each failed the test, which then passed on the restored source.
`man_options.py` now holds each program to its own page and the wrapper
to the publisher's options alone (a wrapper passing the applet-only
`--shot` fails it); `exit_codes.py` reads both pages; `build_wiring.py`
reads `core.pri` with each project that includes it. Each was sabotaged
once and failed.

**Four things the packaging found.** The state directory was made by the
applet's postinst, which stayed behind when the round moved: on a bare
trixie with only `bbq-predictor-server`, the cron path's first round
could not open its lock in a root-owned `/var/lib/bbq-predictor`, and the
key could not be made there either. Under systemd `StateDirectory=` would
have hidden it, so it bit exactly the hosts the holder runs. The server's
postinst makes both directories now, and the applet has no postinst. The
packaged build compiled monocypher and situ's runtime at `-O2 -g`:
`force_debug_info` swaps in `QMAKE_CFLAGS_RELEASE_WITH_DEBUGINFO`, and
the size flags had patched only its C++ twin -- the applet's build had
the same gap. And `make deb` collected `$(VERSION)-1` by name, so the
first changelog entry after `-1` made a good build report its artifacts
"not produced"; it reads the version from `debian/changelog` now.
And the trust store: Qt's network library only recommends
`ca-certificates`, so with `--no-install-recommends` every handshake
failed with "the issuer certificate of a locally looked up certificate
could not be found" and the round stored nothing. The server package
depends on it now, since every provider is HTTPS. With the trust store
in place the round there still stored nothing: WU's key page had begun
answering 404 or a keyless shell, which is sec 2.6.1.3.

## 15.14 The server fetches the stations clients ask for, within a budget

**Raised by the copyright holder 2026-10-23: the applet moves, so the
server has to learn which stations to fetch -- without the stations
mounting up until the one address and the one key are refused for the
traffic.** Until then the server published the one station in
`/etc/default/bbq-predictor`, and a client anywhere else went straight
to scraping, which nothing ever told the server about. Numbers chosen by
the holder: one request admits a station, three new stations per
address per day, fifty stations at most, two weeks without a request
before a station stops being fetched, 2000 Weather Underground requests
an hour.

**The request is the signal; the protocol is unchanged.** A client
already asks for its station's index and head every round, pipelined
with the manifest. `bbq-predictor-serve --demand FILE` appends
`<STATION> <epoch>` for them, deciding in its pure core which requests
become a line, since that is the part a stranger steers:

- a station at most once an hour, whoever asks;
- a station not published only for an address that has not introduced
  three others today, an IPv6 address counting by its /64 and an IPv4
  client on the dual-stack socket by its IPv4 address;
- a full table of addresses still inside their day introduces nothing
  rather than evicting one, which would hand it a fresh allowance;
- nothing while the file holds a megabyte, which means the publisher
  has stopped emptying it; and no address is ever written.

The file is opened before the chroot, never created by the daemon (root
would own it and the publisher could not empty it), and is the
publisher's: made by the server postinst, 0600. Under systemd the unit
names it in `ReadWritePaths=`, since `ProtectSystem=strict` would make
the open fail.

**The two share the file under its `flock`** (since 2026-10-25). The
publisher holds it from its read to its truncation; before that, a
line appended between the two was emptied unread, and since a station
is written once an hour, a new station's first request could wait an
hour to be fetched. The code had called that cost acceptable. **The
daemon never waits for the lock**, because one loop answers every
client and nothing outside it may stall them, so a line that finds it
taken is dropped. Any line not written, whether locked out, refused for
a full file or short-written, is now forgotten as well as dropped, so
the station's next request writes it. Until then, the full-file path
marked a station written although it was not, and the next request for
it was not written either until an hour had passed.

**The publisher schedules** (`src/publish/demand.cpp`, pure). Each run
reads and empties the file, admits up to the ceiling, expires what
nobody asked for in two weeks, and fetches the configured station first
and the rest by who was asked for most recently -- each at five minutes,
or proportionally less often when the stations together would spend
more than the hour's budget, and stopping where the hour's remaining
budget would not cover the next. The cost of a station is what its last
round actually sent, counted by the key source and the API client: the
key page and the API, not the server or the keyless providers. A run
stops starting stations after four minutes. The schedule is kept in the
archive's named values. It is saved once before the first fetch as
well as after the last (since 2026-10-25). The file is emptied as it is
read, and nothing outside bounds a round, so a crash or a shutdown in
the middle of one used to lose every request it had taken. A save that
fails exits 1, since it forgets the hour's spending too.

A station turned away because the ceiling is full is named in the
run's summary line as "N turned away at the ceiling of 50" (since
2026-10-25). Its request was consumed with the file and is lost until
that client asks again, so the line is the only sign that the ceiling
is binding. Whether to raise it is the holder's decision.

**A station id that does not exist is the thing a stranger could fill
the ceiling with,** so a station that says nothing for three rounds in
which some other station answered is dropped and refused for a week.
"In which some other station answered" is the important half: when the
key page fails every station is silent, and blaming them all would drop
the lot.

**The client asks again.** It marked a station the server did not
publish and never asked the server about it again until the station
changed -- so it would never have noticed the station being added, and
its demand would have been one request ever. It now asks again after
an hour (`bbq_unserved_recheck_s`, the daemon's own rate), and the
providers keep running meanwhile, so a server that is down at the
recheck costs nothing: the obvious version switched the station to the
server's outage policy and lost up to half an hour of its bands.

**Two things the live run found.** A run where the only station due was
a silent asked-for one exited 1, which the timer reads as failure; 1 is
now the configured station storing nothing or a publish failing, and an
asked-for station's silence is 3. And publishing a station with nothing
created its directory before finding there was nothing to write, so
every bogus id would have left one behind; nothing is now no publish.

**Measured.** In scratch, unconfined, on loopback: the daemon served
ISTOCK877 and answered ISTOCK822 not served, and both became demand
lines; the next round admitted ISTOCK822, which WU answered 204 -- it
has stopped reporting -- and published nothing for it; a request for
IJOHAN69 was admitted and fetched the following round, every band, five
WU requests, and the daemon served it after a reload. `test_serve` holds
each demand limit at its edge, `test_serve_loop` runs it through the
real loop with a real file (and a full one), `test_demand` the schedule,
and `test_feed_server` the recheck both ways. `make fuzz-serve` drives
the demand tracker with the address and the clock taken from the
request's bytes: three million runs, no report.

**The package, on a bare trixie, 2026-10-23** (`0.1.0-3`, the server
package alone, no recommends, the daemon through its LSB script): the
demand file made `bbq-predictor:bbq-predictor` 0600; the daemon at uid
997 with no capabilities and NoNewPrivs, its root the published tree;
ISTOCK877 served, IJOHAN69 answered not served and both written as
demand; the next round emptied the file, admitted IJOHAN69 and
published it, and the daemon served it after a reload. **That run was
seeded with an archive already holding a key.** Unseeded, every round
failed at the key page (sec 2.6.1.3) and nothing was published, which
is what a fresh server will meet: until one scrape succeeds there is no
key to keep. A failed round counts as the configured station's round,
so the next try is the timer's next one, five minutes on; at the rate
the page carried a key that evening, about one fetch in ten and three
fetches a round, a fresh server should expect its first key within the
hour, and to keep it afterwards.
**Superseded the same day by sec 2.6.1.5**: every page carries a working
key, and a fresh server now gets one on its first round.

**And cold, on `0.1.0-4`** (the page rotation of sec 2.6.1.4), with no
seeded key and rounds five minutes apart as the timer runs them: three
rounds found no key on any of their three pages, the fourth got one at
fifteen minutes and published, and every round after used the stored
key -- the asked-for station's first round sent five requests and no
key page. The rest of the loop passed unchanged: demand written,
IJOHAN69 admitted, published and served after a reload, the daemon
confined and stopped by its script.

**What it does not do yet.** The forecast bands are fetched per station
although they depend only on the place, so stations within a few
kilometres could share them; with fifty stations at about five requests
a round the budget stretches the interval to nine minutes rather than
being exceeded, so this is freshness, not safety. And WU's real limits
are unknown: 2000 an hour is a starting point to raise or lower by what
the publisher's log shows, a 401 or 429 being the first sign.

### 15.14.1 The holder's stations are kept; everybody else's expire

**Set by the holder 2026-11-24.** The applet travels back and forth, and
a station that stopped being fetched after two weeks without a request
would greet a phone back from three weeks away with a gap. That is right
for stations other people use: they are cleared when those people stop
using the app, which is what two weeks without a request means. It is
wrong for the holder's own, so those are named in the server's
configuration instead: `BBQ_KEEP_STATIONS` in `/etc/default/bbq-predictor`,
passed as `--keep`, beside `BBQ_STATION`. Each is configured as
`BBQ_STATION` is: fetched every round, never expired, never dropped for
silence, and not one of the fifty. One taken off the list is an
asked-for station from then on and expires like the rest. `--keep` is
checked before any round, and needs `--demand`, whose schedule holds it.

Tried and withdrawn the same day (b924f2d, reverted): keeping every
station until the fifty were full and then displacing the one asked for
least recently. It answered the travelling phone, but it kept strangers'
stations long after they had stopped using the app, which is the
opposite of what the holder wants for them.

`BBQ_STATION` remains the one station whose failure fails the run, and
the one `BBQ_GEOCODE` aims; a kept station derives its coordinate from
its own first report. Which stations to keep is the holder's list: the
Stockholm ones near the old ISTOCK877, which has been silent since
2026-10-28 (sec 15.12.7).

**Chosen 2026-11-24**, from the stations within about 6 km of ISTOCK877
that answered that afternoon (ISTOCK650 and ISTOCK767 were silent and
are left out): `BBQ_STATION=IJOHAN69`, the nearest at 3.0 km, with
`BBQ_GEOCODE=59.297,18.093`, its own position, since the old value
pointed at ISTOCK877; and `BBQ_KEEP_STATIONS="ILIDIN21 ILIDIN1 IENSKE4
IRSTA33 INACKA27 IENSKE5"`. Seven stations at about six requests a round
are about 500 of the hour's 2000. The Fold was moved to IJOHAN69 the
same day by its settings file, over adb, with the app closed: the
station line rewritten and the derived coordinate dropped, as
`set_station` does; launched once, the app derived 59.2970,18.0930,
IJOHAN69's own position, which it does only when the station answers. The Fold was given the arm64 build of aef1ded at 21:41 the same day,
`adb install -r` over the 2026-10-29 build, its archive and settings
kept (a copy taken first). Launched while the phone was dozing, it
scheduled no background job and fetched nothing, so its first round
from the server waits on the holder opening it.

**On -01 from 19:25 the same day** (0.1.0-10, inbox 20261124T1825Z):
the first round read "8 of 8 due station(s) fetched, 8 wanted, 63 of
2000 WU requests", ISTOCK877 the eighth until silence drops it. Each new
station was partial only for its observed band, the history endpoint
running 4 h 40 to 50 min behind the stations' own current reports, a
message the feed already gives by name. Fetched back from here, the
manifest and every station's head and index verified under the built-in
key, the heads the sizes the host reported. The daemon keeps a
connection open ten seconds for further requests, so a probe that
reads until the close waits that long per request: read the length the
response header gives instead.

## 15.15 The server half builds for an older release

**The holder's server runs Devuan daedalus** (2026-10-23), built on
Debian bookworm: glibc 2.36 and Qt 6.4.2, where the packages built here
on excalibur want 2.38 and 6.8. They would not install there, and the
fix is to build there.

**The server half builds on Qt 6.4; the window does not.** Built in a
bookworm container, the code stopped first on `QTimeZone::UTC`, which
is Qt 6.5 -- twenty uses, four in sources -- and `bbq_utc()` in
`model/series.h` now returns it on 6.5 and later and `QTimeZone::utc()`
before, the same instants, so the newer Qt keeps exactly what it had.
After that the publisher and the daemon built and linked Core, Network
and Sql, and every test project built except `test_view` and
`test_window`. What still fails is the window's own: 6.5's colour scheme
(`Qt::ColorScheme`, `QStyleHints::setColorScheme`) and `QPermissions`.
Porting those would make an applet nobody runs on a server, so it was
not done.

**`SERVER_ONLY=1`** builds, tests and installs the publisher and the
daemon alone: `make` skips the applet, `make install` is
`install-server`, and `make test` builds in `build-test-server` -- a
directory of its own, since one tree reused across the two would keep
whichever Makefile qmake wrote first -- without the two window tests and
`test_seed`, which drives the applet. `test_publisher`'s applet case is
skipped only when `BBQ_NO_APPLET=1` says there is no applet; an applet
that is merely missing still fails it. The Debian profile
`pkg.bbq-predictor.server-only` sets it, drops the applet's package, and
drops the two build dependencies only the window needs:

    DEB_BUILD_PROFILES=pkg.bbq-predictor.server-only make deb

**`make deb-daedalus`** does that in a `debian:bookworm-slim` container
(`tool/build-in-container.sh`), from HEAD as committed and monocypher at
its gitlink, with the build dependencies `apt-get build-dep` reads from
`debian/control` under the same profile -- exactly what is declared and
nothing else, which is what the next paragraph's gap needed to be
found. The package is versioned below the excalibur one it would be
replaced by on an upgrade, `0.1.0-4~daedalus1`, by a changelog entry the
container adds to its own copy, and lands in `DEB_DIR` owned by the
caller rather than by the container's root. Where docker needs the
group, `sg docker -c 'make deb-daedalus'`.

**Two things bookworm's own tools needed.** Its debhelper (13.11.4)
looks for systemd units only in `lib/systemd/system`; the move to /usr
was reverted in 13.5.2 and allowed again in 13.11.6, so `debian/rules`
moves the units there first on a debhelper older than that and leaves a
newer one alone.

**On Devuan daedalus itself** (`devuan/devuan:daedalus`, the package
alone, cold): 114 packages, the accounts made by
`systemd-standalone-sysusers` with no systemd running, the daemon
confined by its LSB script, demand written and the asked-for station
admitted -- and no data, because four rounds over twenty minutes found
no key on any of twelve page fetches (sec 2.6.1.4). The holder decided
to upgrade the server to excalibur rather than install this.

**And a gap the clean build found in every build.** The tests open SQLite
archives, and Qt loads its SQLite driver at run time, so no link names
it and `Build-Depends` never had it. This machine has it because the
applet does; a bookworm container with exactly the declared build
dependencies failed every store test with "Driver not loaded" -- 5 of
19 binaries. `libqt6sql6-sqlite <!nocheck>` is declared now.

## 15.16 The publisher's rounds keep the bands' own intervals

**Found 2026-10-23 reading the publisher's logs: every round fetched
every Weather Underground product** -- current, observed, nowcast and
hourly, four requests every five minutes per station -- where sec 2.5.1
gives them five, ten, fifteen and sixty minutes. The feed keeps those
intervals in memory, which serves the applet's long-lived process and is
forgotten by a publisher that is a new process every round; and the
round began with refresh(), which is the applet's "everything, now". So
the publisher spent 48 requests an hour per station where 23 were
meant, against the one budget and the one address of sec 15.14.

**A scheduled round** (`bbq_wu_feed::set_scheduled`, the publisher's
alone): each band is fetched when its interval is up, timed from its
last SUCCESS -- so a round that got no key retries next round rather
than an interval later -- with thirty seconds of slack for the timer's
own jitter. The successes, the backfill's attempt, and the coordinate
the station's own reply supplied are kept in the store per station
(`schedule/<STATION>`), since the observed reply that would supply the
coordinate may not be due. The applet's refresh is unchanged.

**The head is completed from the last one.** A round that brings the
current reading alone must not publish a head of that alone, or a new
client gets no forecast for up to an hour. A band this round did not
fetch is carried from the previous head, read back as a client reads it
-- signature against this key, so one another key signed is carried
from not at all -- and keeps its own fetch time, so a client still sees
how old it is.

**Two things the live run found.** A round fired seconds after the last
had nothing due, so the composite held no current reading and the
verdict said "nothing covers now" and exited 1. A current reading that
arrived within its fifteen-minute validity (sec 3.9) now covers now in a
scheduled round, in the verdict and in the report the demand schedule
reads -- where, wrong, it would have counted a station as silent and in
three rounds dropped it. And the backfill of yesterday, six hours apart
by design, was asked every round for the same reason as everything
else; its stamp is kept with the rest.

**What a round did not fetch keeps its age** (2026-12-21). A round that
mended an old day while today's readings were not due (sec 12.13.4)
loaded them from the archive with no fetch time, and the head said so:
until the next round every applet reading the server showed "Never
updated" over a live graph. Seen on vibes.se in the rounds of 21:35 and
21:45. The observed band's time is now taken from the kept schedule.

**A round that asks for nothing ends at once** (2026-12-21). The wait
began after the round had already settled, so one started within seconds
of the last sat out its thirty seconds and named every band as
unanswered. The timer's rounds are five minutes apart and never met it;
somebody running the publisher by hand did.

**Measured:** ISTOCK877's round fell from four WU requests to one when
only the current reading was due; a round seconds later had nothing due
and exited 0; the head kept every band. `test_feed` runs three feeds on
one store as three rounds and reads what each attempts; `test_publish`
publishes an hourly band, then the current reading alone, and finds both
in the head with their own fetch times -- and none carried from a head
another key signed.

## 16. The home-screen widget

A resizable Android app widget showing the forecast graph. Asked for by
the copyright holder 2026-09-04.

### 16.1 It draws a picture the application rendered

**The widget does not render anything.** The graph is Qt drawing a
composite of four bands with this project's palette, interpolation,
smoothing, grill windows and corrected series; reimplementing any of
that in Java would be a second renderer to keep in step, and the two
would disagree the first time either changed.

So the contract is a file. The application writes `widget.png` beside
its archive whenever the composite changes, and tells the widget it has.
`GraphWidget.java` reads it and nothing else.

**Written through a temporary and renamed**, because the host can decode
the file at any moment and a half-written PNG decodes to nothing. The
widget treats an undecodable file as "no picture yet" rather than as an
error, which is the right way for that race to land.

**The GRAPH is rendered, not the window.** A widget is a glance at the
weather; the station picker and the interpolation drop-down are neither
glanceable nor wanted at that size.

### 16.2 A stale picture must not look current

This is the whole of what the widget has to get right. **A forecast that
looks current and is six hours old is worse than no widget, because
somebody lights a fire on it.**

So the age is read from the file's own modification time when the widget
is drawn -- not from a timestamp rendered into the image, which would
freeze at render time and go on claiming to be fresh for ever -- and
past twenty minutes it is stated in words over the picture. Twenty
because a station reports about every five and the application refreshes
on that cadence, so three missed rounds is the first point at which the
picture is describing a sky that has moved on.

**The empty state is said too.** No file, or one that will not decode,
shows "open bbq-predictor once" rather than an empty frame -- which
reads as a broken widget instead of one waiting for its first run.

### 16.3 A widget shape is not the on-screen shape

The graph is as tall as whatever it sits in: 840 by 1047 on a folded
Fold 3, which is portrait. A home-screen slot is wide and short, so
fitting that picture into one leaves most of the widget empty and the
graph too small to read.

**Rendered at 1000 by 440 by resizing for the grab and putting the size
straight back.** `grab()` paints into an offscreen pixmap rather than
onto the screen and the layout restores the geometry on its next pass,
so none of it reaches the display. On a device with a 2.625 pixel ratio
that lands as 2625 by 1155, sharp enough for a launcher to scale.

**The alternative was a second graph object configured to match the
first, and it was rejected on a count: twelve setters.** A thirteenth
added later would be missed silently, and the widget would quietly stop
agreeing with the window it claims to show -- the same shape as a second
renderer, arrived at from a different direction.

### 16.4 What owns the ground

`harmonization.md` settles that a surface drawn onto somebody else's
chrome must be legible either way, because it has no ground of its own
to fall back on. A widget is exactly that case, and it splits in two
here:

- **The graph carries its own background**, because the application
  paints it dark or light. That picture is legible on any wallpaper
  without the widget knowing which scheme is in use.
- **The two text views do not have that luxury** -- Android draws them
  over whatever is behind them -- so each carries an opaque strip of its
  own rather than trusting the ground it lands on.

### 16.5 What was verified, and what is left to a person

Verified on the device rather than argued:

    receiver in the packaged manifest   aapt2 dump xmltree
    resources packaged                  res/layout, res/xml present
    GraphWidget in the dex              classes4.dex
    provider registered by Android      dumpsys appwidget
    picture written on refresh          118959 bytes, 2625x1155 PNG
    no half-written leftover            only widget.png in files/

**Two probes were wrong before they were right, both caught by
controls.** The dex search reported the class missing, and a control
looking for `PageFetch` -- known to be present -- found neither, which
said the probe was at fault rather than the build: multidex, and the
answer was in `classes4.dex`. And `dumpsys appwidget` reported no
provider when it was run three seconds before the install finished
registering it -- a measurement taken before the state existed.

**Adding the widget to a home screen is the one step left to a person.**
There is no reliable way to place one from adb: binding is the
launcher's to do, and it is done from its widget picker. Everything up
to that point is confirmed.

### 16.6 What it does not do

**The picture only changes while the application runs.** There is no
background render: doing one means Qt in an Android service, which is a
considerably larger piece of work than the widget itself, and the
honest version of not having it is the age being stated rather than the
staleness being hidden.

So the widget is current if the applet has been open recently and says
how old it is otherwise. Whether that is enough, or whether the fetching
should move into a service, is a decision rather than an oversight --
and it is the same question sec 15.5 asks about the server, from the
other end: if a machine somewhere is fetching around the clock, the
phone's widget wants ITS picture rather than one of its own.

### 16.7 The controls were flush against the screen edge

Found in a screenshot taken to show the widget, on the Note 9 rather
than the Fold: `Station:` read as `tation:` and the `Pin` box was cut.

**The first explanation was mine and was wrong.** The widget render
resizes the graph to 1000 logical pixels on a screen about 411 wide,
which is exactly the shape of fault that would clip a window's left
edge. So it was tested rather than assumed: a build with the resize
removed, installed, photographed. **The clipping was identical.** The
resize was restored, having been cleared rather than merely suspected.

**The second reading was wrong too, and in the other direction.** From
the full-resolution screenshot the content looked shifted left by some
fourteen pixels. Measured -- first non-background column per row -- it
was 2. Nothing was off-screen: the label simply started at the edge and
its first glyph was shaved by a pixel or so. **A downscaled screenshot
read by eye had produced a fourteen-pixel shift that did not exist.**

**The real fault is two questions that looked like one.**
`apply_margins` zeroes the horizontal margins on mobile, and sec 10.5
argues that correctly: a margin either side of the plot is lost plot
rather than breathing room. The CONTROLS sit in the same root layout and
inherited it, and a label is not plot -- there is nothing to gain by
running it to the edge and a glyph to lose.

So `bbq_metrics` carries `control_margin`, 8 on mobile and 0 on the
desktop where the root layout already supplies one. The plot still runs
to the edge.

**Asserted as a relationship rather than as either number**, so it
survives both being retuned: the controls must be inset where the root
layout is not. Watched failing by setting the mobile margin back to 0.

Measured on the device, same rows, same method before and after:

    controls   first ink 2  ->  8      (and the glyph itself 21)
    graph axis first ink 0  ->  0      (still edge to edge)

**And that scalar was measuring the wrong thing**, which the pictures
showed and the number did not: 8 is the scroll area's own border, not
the letter. The text moved to about 21, which is the 8 logical pixels
this device's 2.625 ratio predicts. **The measurement agreed with the
fix for the wrong reason**, and only putting the two crops side by side
said so.

### 16.7.1 The widget commit broke the test build

`aab8b28` added `widget_picture.cpp` to the application's `.pro` and not
to `test_window.pro`, which links `main_window.cpp` itself. The suite
did not build, and it was pushed that way.

**It was pushed because the suite was not run.** `make` and `make style`
both passed and both were run; `make test` was not. The commit before it
had run the full suite, and the habit lapsed on the change that most
needed it -- a new source file is exactly the edit that reaches consumers
nobody is thinking about.

Nothing detected this but the next build. The `.pro` files each name
their sources, so a file added to one is added to no other, and there is
no gate that would have said so. Recorded rather than fixed with
tooling: `fmake` reads a tree and works out what links against what,
which is the shape of thing that would remove the class, and adopting it
is a decision rather than a patch.

### 16.8 The database file was not the archive

Found while reading a screenshot for something else. On the Note 9,
`history.sqlite` was **4096 bytes** -- one page -- and
`history.sqlite-wal` was **3.9 MB**. Every observation, every pending
forecast and all the verification lived in the log.

**Nothing was at risk and nothing was wrong.** WAL is doing what it is
for, SQLite reads the pair as one, and the data is durable. The fault is
not in the store; it is in what everything ELSE assumes.

**A copy of one file is silently empty rather than obviously broken.** A
backup, a file manager, a pull off a device, `adb exec-out ... cat
files/history.sqlite` -- each takes the database and believes it has the
archive. It opens, the schema is there, the tables are there, and every
one of them has no rows. That is the worst way for a copy to fail: an
empty archive and a corrupt file look nothing alike, and only the second
gets investigated.

It had already happened here. Pulling this archive to diagnose the pin
question earlier in the session worked only because both files were
taken deliberately.

**So the log is folded back in when the applet stops being looked at**,
and the store's destructor does it too. `TRUNCATE` rather than
`PASSIVE`: passive folds what it can and leaves the log at whatever size
it had reached, so the database is complete while the file beside it
still looks like the real archive. Zero length is unambiguous to
whoever finds it.

**The application-state hook is the one that matters, not the
destructor.** On a desktop the destructor is the moment it happens. On
Android a destructor is usually never reached -- the process is killed
rather than asked to leave -- so a checkpoint only on exit would run
almost never on the platform where the archive is hardest to get at.
`Inactive` rather than `Suspended`, because `Suspended` is not
guaranteed to arrive before the process goes.

**The test asserts the hazard rather than the mechanism.** It writes 200
observations, checkpoints, copies the database WITHOUT its log -- the
mistake being guarded against, performed deliberately -- and opens the
copy expecting 200 rows. Asserting that a pragma was issued would pass
against a pragma that did nothing.

Watched failing: with the checkpoint stubbed to return true and do
nothing, the copy opens clean and reports zero.

Measured on the device, one session, sizes in bytes:

    before, old build          4096 db    3930512 wal
    running, new build       319488 db    4120032 wal
    after HOME               319488 db          0 wal

And then the thing the whole section is about -- the database pulled by
itself, no log beside it:

    ISTOCK877   880 observations, newest 2026-09-04 02:04:27
    verification rows 12
    pending forecasts 1861

Before this it would have been an empty 4 KB file.

### 16.9 The line that explains a wrong graph was the hardest to reach

`ISTOCK877` stopped reporting at 02:04 and stayed quiet for twenty
hours. The graph went on drawing an observed band that ended the
previous night, and the applet said so -- on the last row of a scrolled
pane, behind seven controls nobody had a reason to scroll past.

**Sec 2.4 says a band that fails must not fail invisibly**, and
below-the-fold-in-a-scroll-area is as close to invisible as makes no
difference. On the phone, where the screen is smallest and the graph
hardest to read, the one line that would explain it was the least
reachable thing on screen.

**The freshness line was the right home and stayed there.** There is
already a decision about where messages go: the locator's
"no position" is deliberately NOT put on this line, because that label
is rewritten on every fetch and because the message is about the device
rather than about the data. A failed band is about the data, so the
line is correct. What was wrong was where the line sat.

So it leaves the control pane for the root layout, directly under the
graph -- verdict, graph, this, controls. Removed before inserting,
because `set_layout` runs again on every rotation and unfold and this is
a fold.

**In BOTH shapes, and the desktop was the worse of the two.** The first
version of this fix changed mobile only, on the reasoning that the
desktop row had room. It does not: at the default 820 pixels the row
overflows and the label, sitting after a stretch at the far right, was
clipped off the edge entirely. **The shape most likely to be run was the
one that never showed the line at all** -- and it was found only by
rendering the desktop layout and looking at it, an hour after the mobile
half had been committed as done.

That is this section's own lesson arriving twice: a fix aimed at the
platform where a fault was NOTICED is not the same as a fix aimed at
where it exists. One home for the line, both shapes, and the special
case is gone rather than doubled.

**It costs a line of plot, and that is the right trade**: a graph with a
hole in it and no explanation is worse than a graph one line shorter.

Seen on the device afterwards, which is the only way this was ever going
to be checked:

    Oldest band fetched 23:58:58   last error: observed: ISTOCK877 has
    not reported for 1194 minutes

**And moving it reintroduced sec 16.7's bug at the new address.** The
root layout runs edge to edge because the PLOT wants every pixel; the
freshness line is a label, and it arrived on the device reading
"ldest". The same `control_margin` fixes it, which is the earlier
finding's principle rather than its patch: **a margin decision belongs
to what is being drawn, not to which layout something happens to sit
in.** Set back to zero on the desktop, where the row supplies it.

That is twice in one evening that a label moved into the edge-to-edge
region and lost a glyph. The first was inherited by accident; the second
was written by somebody who had just fixed the first, which is the
better argument for stating the principle in the metric's own comment.

### 16.10 The desktop control row could not wrap, so it lost controls

At the default 820 pixels the desktop row overflowed and `Wind`,
`Steady scale`, `Layout` and `Theme` were past the right edge. The
pane's horizontal scrolling is off -- deliberately, sec 10.8 -- so there
was nothing to scroll to them with: four controls simply gone until
somebody widened the window, with nothing saying so.

A flow layout wraps instead (qtkit's since 2026-12-17). Qt has no wrapping layout; a
`QHBoxLayout` squeezes to minimums and then clips. The pane's height cap
is lifted in this shape, so wrapping costs plot rather than
reachability, and only at widths where the alternative was losing
controls entirely.

### 16.10.1 Two defects in the layout that wrote it, both mine

**The pane sat mostly empty with a scrollbar, at every width.**
`QWidget::sizeHint` defers to `QLayout::totalSizeHint`, and for a
height-for-width layout that asks `heightForWidth(sizeHint().width())`.
The first version returned `minimumSize()` as its `sizeHint` -- the
width of the widest single item, about 150 pixels -- so the height came
back as all thirteen controls on lines of their own, some 390 pixels,
and `setMinimumHeight` made the pane demand that whatever the window
was. **The preferred size of a wrapping row is the row unwrapped; the
minimum is the widest item, which is what lets it wrap at all.**

**And I blamed the wrong thing first.** Seeing the pane equally empty at
1900 pixels, where nothing needs to wrap, I concluded the flow layout
was not the cause. Wrong: wrapping was not the cause, and the layout
was -- through its size REPORTING, which is width-independent. What
settled it was reverting only the flow layout and rendering the same
width again: compact without it, empty with it. **"Not the mechanism I
was thinking of" is not "not this change".**

**Then the fix was one pixel short.** A default-constructed `QSize` is
`(-1, -1)`, not `(0, 0)`, so accumulating the row width from it gave 761
where the row needs 762 -- and the last item wrapped at the layout's own
preferred width, the one width it exists to fit. Caught by the test,
which asserts exactly that and failed on the corrected code before the
correction was correct.

The test asserts relationships rather than pixels: at its preferred
width the row is one row, its minimum width is smaller than that or it
could never wrap, and halving the width wraps it to more than one row
and fewer than all. Watched failing with `sizeHint` put back to
`minimumSize`.

Rendered at 820 and 1900 rather than reasoned about. At 820 the controls
wrap to two lines with everything reachable and the graph keeps the
majority of the height; at 1900 they sit on one line as before.

### 16.11 The light theme, swept after a night of layout changes

Six layout commits landed in one session and every one was looked at in
the dark theme, because that is what this machine's desktop reports.
Rendered in light, both shapes, with `XDG_CONFIG_HOME` pointed at a
scratch directory holding `theme=light` -- which forces the answer
without opening the real configuration, and is worth knowing as the way
to check the other scheme at all.

**Nothing was wrong.** The freshness line sits under the graph in both
shapes, the controls carry their margin, the row wraps at 900 pixels,
the grill window draws in the light palette's orange and the now marker
in amber rather than the dark theme's yellow.

**One thing looked wrong and was not, which is why it is written down.**
The `bias-corrected` caption reads faintly against white, and the
obvious conclusion is that a colour chosen for a dark ground is being
reused on a light one -- there IS only one `corrected` value for both
themes, where nearly every other element has two, so the story fitted.
Measured, it does not:

    corrected #8b6bb1 on #16181a (dark)  4.10:1
    corrected #8b6bb1 on #ffffff (light) 4.34:1

**It is better on light than on dark.** What the eye was reacting to is
the caption crossing the red curve, which happens in both themes and is
already mitigated: the text is drawn eight times in the background
colour before it is drawn in its own, for exactly this reason.

So the single shared colour is not an oversight to fix, and the next
reader who notices the faintness can stop here rather than repeating the
measurement.

**And the night's own countable claims were checked against the code**
rather than left to be believed: `control_margin` 8 and 0, the widget
picture at 1000 by 440, its twenty-minute staleness, the kilometre of
discovery movement, the three-hour backfill tolerance and six-hour
interval, the timer's five minutes, `SuccessExitStatus=3`, and the
tray's two hours. Ten for ten. That is the cheapest sweep in this file
and the one most worth doing while the prose is still warm.

### 16.12 The dry-spell allowance was applied to one of the two places

**The fix below is right and the reason first given for it was wrong.
The wrong reason is kept here because it is the more useful half.**

It was found by asking why a phone said `record: none yet` after a week,
and the answer offered was that the bucket held temperature and wind and
no rain, the line reporting all four quantities together so one that
never scores holds the whole line. **The line does no such thing:**

    if (temperature.count == 0 && rain.count == 0 && verdict.count == 0)

Any ONE of the three suffices, so a missing rain quantity could not have
held it. The real cause is that the record describes the band and lead
bucket of the WINDOW BEING SHOWN -- `Sun 16:04`, some 27 hours out --
and the archive holds buckets 0, 1, 2, 3, 7 and 8 with nothing at that
lead. `none yet` was correct, and would have been correct with rain
scored perfectly.

**The condition was three lines from the claim and was not read.** The
bucket table was read, the quantity that was missing was noticed, and a
mechanism was supplied that fitted it -- the frame arriving before the
evidence, for the fourth time in this session. What settled it was
reading the `if`.

**What survives is the defect itself**, which is real and was found by
the wrong question:

**Rain was never scored on a dry day.** The stuck guard refuses a
quantity whose observations never move, which for temperature or wind is
a broken sensor. Sec 12.20.1 already established that for rain a flat
zero is the ordinary state of good weather and gave the VERDICT an
exception -- and the same argument, in the same paragraph, was not
applied to scoring the rain quantity itself. One `if` got the allowance
and the other did not.

**The discarded case is the informative one.** A forecast that promised
rain on a day that stayed dry is exactly the error worth recording, and
it is only visible against observations that are all zero. The refusal
threw away the over-forecast and kept nothing.

**Two call sites, and the existing test could not see the second.** The
verdict's dry-spell test passes with the new allowance removed, because
the verdict's own exception was never the missing one. Only a test
asserting that `precip_rate` itself is scored catches it -- watched
failing with the allowance stubbed to false, where it reports "rain went
unscored because the sky was dry".

The new test also pins what the score should SAY: 2 mm/h promised
against a dry day is a mean absolute error of exactly 2, which is the
number the refusal was throwing away.

**What it does not do is repair the past.** Verifying consumes the
pending forecast, so pairings already scored without rain cannot be
scored again -- the allowance applies to what verifies from here.

**Measured on the device the same evening, and the archive shows it.**
ISTOCK877 resumed and the backfill filled in the whole of 2026-09-04,
taking the store from 880 observations to 1120 and putting 240 new
pairings through verification under the new code:

    before   precip_rate in 2 buckets, 8 samples
             temperature in 4 buckets, 62 samples
    after    buckets scoring all four quantities in lockstep --
             band 3 bucket 0: grill 26, precip_rate 26,
             temperature 26, wind 26

**Bucket 7 is the control nobody arranged.** It was scored before the
fix and still holds two quantities across 48 samples; bucket 8, scored
after, holds four across 102. The old shape and the new one are sitting
in the same table.

The record line still reads `none yet`, and that is the paragraph above
rather than a fix that failed: nothing has been scored at the lead the
displayed window needs.

### 16.13 The palette holds, and the naive way of asking says it does not

Swept every graph colour against its background in both schemes, and the
first sweep reported **eleven** violations in a palette that has none.

**The wrong population, again.** Gridlines are meant to be faint --
that is what a gridline is. Band shading, the rain wash and the grill
window are FILLS rather than ink. And the readout's text is drawn on the
readout's own box, not on the plot, so measuring it against the plot
background asks about two colours that never meet. Every one of those
came back as a finding.

**Which pairs actually meet is the whole of the knowledge**, and with
the right pairs the palette is clean:

    pair                              light   dark
    axis text on the plot              8.86  10.36
    temperature on the plot            5.16   3.45
    corrected on the plot              4.34   4.10
    day divider on the plot            6.88  17.80
    stale warning on the plot          5.16   3.45
    readout text on its own box       12.42  11.83

Two sit just under the 3:1 floor and both are deliberate: the now marker
at 2.96 on light, where amber was chosen ON PURPOSE because the dark
theme's brighter yellow is wrong on white, and the readout's border at
2.94 on dark, which is the edge of a box whose own text clears the floor
at 11.83.

**It is a gate rather than this paragraph**, because the pair list is
the part worth keeping and a paragraph does not run: `make style`
now carries `tool/palette_contrast.py`, with the pairs named, the two
exceptions allowed by name with their measured values and reasons, a
control that refuses if the arithmetic stops working, and a refusal if
the pattern stops matching any colours at all.

Watched failing both ways: a data colour dimmed until it fails on dark
is named with its ratio and the scheme, and breaking the contrast
arithmetic makes the control refuse rather than report a clean palette.

**Three sweeps tonight came back empty and this is the third**, which is
worth saying plainly: the light theme, the missing lead buckets and the
palette. Each looked like a finding first, and in each case the
instrument was wrong rather than the code. The instruments are recorded
so the next person spends the time on the code instead.

## 16.14 "none yet" was claiming something the archive contradicted

The record line said `record: none yet` on a phone holding some 500
scored samples. Not a display bug in the ordinary sense: the record
describes the band and lead of the WINDOW being shown, and there was
genuinely nothing at that lead. Sec 16.12 establishes that.

**What was wrong is the sentence.** Its own comment justifies it as
"nothing has been checked yet, which is a different thing and the normal
state of a fresh install" -- and that reading was false. A reader
wondering whether the archive was doing anything was told, in as many
words, that it was not.

**A fresh install and a lead that has not come round yet are opposite
answers to that question**, and they shared a sentence. One means give it
a week; the other means it is working, just not for tomorrow afternoon.

So the store is asked whether it has scored anything at all for this
station, and the lead is named when it has:

    nothing anywhere      record: none yet
    nothing at this lead  record: none at 1d yet

**Found by walking past it twice.** It was read as correct in sec 16.12
-- and it IS correct about the lead, which is what made the second
reading stop there. The third look was at the comment rather than the
condition, and the comment is where the claim lives.

Watched failing with the store's count stubbed out, where the line
reverts to `none yet` beside 500 banked samples.

## 16.15 The daemon's archive cannot be read by the machine's owner

`DynamicUser=yes` was chosen so the fetching service runs as an account
that exists only while it runs. It has a consequence that was not stated
when it was chosen, and it is not a small one. From systemd's own
manual, read rather than recalled:

    /var/cache/private, /var/log/private and /var/lib/private ... are
    host directories made inaccessible to unprivileged users, which
    ensures that access to these directories cannot be gained through
    dynamic user ID recycling. Symbolic links are created to hide this
    difference in behaviour.

So `StateDirectory=bbq-predictor` is really `/var/lib/private/
bbq-predictor`, mode 0700, with `/var/lib/bbq-predictor` a symlink into
it. **The archive is root-only.**

**That is a worse trade here than it looks in general**, and the reason
is this project rather than security. The archive IS the product: sec 15
exists so verification accumulates on a machine that stays up, and every
diagnosis in this session -- the pin question, the dry-spell gap, the
lead buckets, the WAL -- was made by opening an archive and querying it.
An archive the owner cannot read without `sudo` is one they will not
read.

**Settled by the copyright holder 2026-09-05: a fixed system user, so
the archive is readable.** The trade was a little uid-recycling
isolation against an archive that can be inspected the way every other
one here has been, and the archive won because it is the product.

### 16.15.1 What that took, and what it proved

`User=bbq-predictor` with `Group=`, and the account created at install
time from a `sysusers.d` snippet -- the Debian-native route, wired by
`dh-sequence-installsysusers`, rather than hand-written `adduser` in a
maintainer script.

**`StateDirectoryMode=0755` is stated rather than inherited.** It
happens to be the default, and the readability is the entire point of
the change, so it is written down where somebody changing it will see
what they are changing.

**Dropping `DynamicUser` drops what it implied, silently.** From the
manual: *"If DynamicUser= is enabled, RemoveIPC= is implied (and cannot
be turned off)."* `PrivateTmp` was implied too and was already stated.
`RemoveIPC=yes` is stated now, so the change gives up the isolation it
meant to give up and nothing else.

**And the /var/lib/private rule really is conditional**, which is the
claim the whole change rests on -- checked in the manual rather than
recalled: *"If DynamicUser= is used in conjunction with ... and
StateDirectory= is slightly altered: the directories are created below
... /var/lib/private."* With a fixed user there is no alteration.

Measured in a container, package installed with its real dependencies:

    account   bbq-predictor:x:995:995:...:/var/lib/bbq-predictor:
              /usr/sbin/nologin
    verify    systemd-analyze verify, exit 0
    directory drwxr-xr-x bbq-predictor bbq-predictor
    archive   -rw-r--r-- bbq-predictor bbq-predictor
    read      as `nobody`: "SQLite format 3\0"

**One link was not executed by systemd**, and it is worth naming: there
is no systemd running in that container, so the state directory was
created by hand exactly as the unit specifies rather than by the unit.
What is proved is the account, the unit's validity, the mode, and that
an unprivileged reader can open an archive written by that account in
that directory. What is inferred, from the manual, is that systemd
creates it that way.

**The manual page said the wrong thing meanwhile**, listing
`/var/lib/bbq-predictor/history.sqlite` as the timer's archive without
saying it cannot be opened. It now names the `DynamicUser` consequence
and gives the `sudo` invocation that works.

**And the general shape is worth keeping**: a hardening option was
chosen for what it prevents and adopted without asking what it costs.
The cost was one manual page away and was not looked up until somebody
asked how the daemon works.

## 16.16 The exit codes are a contract, and four files state them

Asked which source files no test links, and the answer was five:
`main.cpp`, the two `net/` diagnostics, `tray_icon.cpp` and
`fetch_once.cpp`. The last is the one that mattered, because sec 15.7.1
made its return values load-bearing this same evening.

    src/wu/fetch_once.cpp      the codes the program returns
    src/wu/fetch_once.h        what callers are told they mean
    packaging/systemd/...      SuccessExitStatus, forgiving one
    packaging/bbq-predictor.1  the EXIT STATUS a reader is given

**Drift fails silently and in the worse direction, either way it goes.**
If the partial code is renumbered and the unit is not, the timer marks
itself failed every time a station is briefly quiet -- noise that buries
a real fault. If the unit is widened instead, it forgives the outage it
exists to report. Neither shows up in a test run, a package build or a
lint.

**The only thing that had ever checked them was one person, once, by
hand** -- running `--fetch-once` against a quiet station for 3 and under
`unshare -rn` for 1. That is evidence and it is not a guard.

`tool/exit_codes.py` runs from `make style`. Watched failing three ways,
each naming the file to fix:

    unit widened to "1 3"        the unit forgives ['1 3'], not ['3']
    program renumbers 3 to 4     the program no longer returns 3 ...
                                 4 is returned but not in the manual ...
                                 4 is returned but not named in the header
    a code dropped from the man  2 is returned but not in EXIT STATUS

**The header check is deliberately the weaker question** -- does the
number appear -- because the alternative is parsing prose, and a checker
that parses prose breaks when somebody rewords a sentence correctly.

The control is inside and runs first: a stand-in function returning 0
and 7 must parse as exactly that, so a pattern that has stopped matching
refuses rather than agreeing with everything.

**What this does not do is test the program**, and the four files
agreeing says nothing about whether 3 is returned in the right
circumstances. That is still one person, once, by hand. The gate guards
the contract, not the behaviour, and those are different claims.

## 16.17 Testing the tray took three fixtures, and two of them passed

`tray_icon.cpp` had no test. It is glanced at rather than read, which
its own comment gives as the reason it is the likelier place for a stale
number to be believed -- and nothing checked that staleness was said at
all.

**The staleness test was straightforward** and caught its sabotage
first time: never fetched says so, five minutes old says an age and no
more, three hours old says STALE in words as well as colour. Widening
the two-hour threshold to nine fails it.

### 16.17.1 The second test named the hazard and did not reach it

The interesting case is sec 3.18.1's: radar carries no temperature after
its first step, and when it owns `now` the tray must not read from it.
Three fixtures were needed and the first two **passed against the broken
code**.

**The first gave the observed band samples covering now.** Observed is
priority 300 and radar 250, so observed won either way and radar never
owned the instant. The fixture asserted something true of both versions.

**The second ended the observed band, which reached the right branch,
and then asserted on the reading.** That does not change: the
temperature comes from `resolved_at`, which is band-agnostic, so it
appears whichever band owns the instant. The assertion was on the half
that is identical.

**What changes is the attribution**, and only printing the tooltip under
both versions showed it:

    owner_at   15.0 C from hourly
    at()       15.0 C from radar

So the fault today is the tray stating that a reading came from a band
which has no temperature in it. The third fixture asserts that, and it
fails under the sabotage that defeated both earlier ones.

**Two lessons, and the second is the one worth carrying.** A fixture has
to reach the branch -- the priorities decide that, and they had to be
read rather than assumed. And having reached it, the assertion has to be
on the thing that DIFFERS: sec 12.3's *choose a fixture so the plausible
wrong answer and the right one differ* is usually read as being about
the fixture, and half of it is about the assertion.

**The original defect is not what this guards, and the entry says so
rather than implying otherwise.** The comment in `tray_icon.cpp`
describes the tray falling to "--" and "No reading for now", which the
current shape cannot do, because the temperature no longer comes from
the owning band. What remains reachable is the wrong attribution, and
that is what is now pinned.

## 16.18 Attribution had no test, and main.cpp was never untested

Sec 16.16 listed `main.cpp` among the files no test links, which was
true and misleading. **`test_seed` drives the real binary as a
subprocess**, so the seed guard -- refusing to write invented statistics
into the real archive -- has been covered all along. Not being named in
a `.pro` is not the same as not being exercised, and the earlier list
implied it was.

That harness is the right tool for a gap it had not been pointed at.
`harmonization.md` asks every private project to name the copyright
holder in `--version`, and nothing checked that it was there.

**The way that line goes is not somebody deleting it.** It is a version
string being reworked and the second line going with it, silently, in a
commit about something else. So the test asserts the name and the
address -- not the year, which is the project's own and moves.

**And it asserts the SHAPE of the first line**, which is the part that
would have been lost by a well-meaning tidy: apt-emerge's note, quoted
in `harmonization.md`, is that the first line is what scripts parse, so
the attribution goes on a line of its own rather than being appended.
Watched failing both ways -- attribution removed, and attribution
appended to the parsable line.

A second case covers `--help` pointing at `bbq-predictor(1)`.
`tool/man_options.py` keeps the page honest about the program; nothing
kept the usage honest about the page. `--help` documents eight options
of twenty-one, which is fine only while it says where the rest are.

**One error worth recording, because it was mine and instant.** The
first version called `waitForFinished` after `run()`, which already
waits -- asking a finished process to finish answers false, and both
tests failed on a program that had worked perfectly. Reading the
helper's body took ten seconds and would have saved the round trip. It
is the same shape as the rest of this session: a contract assumed rather
than read.

## 16.19 A defect the same evening's fix created

Sec 16.12 began scoring rain through dry spells, which was right. It
made a second thing routine that had been nearly impossible before.

**Brier skill is measured against always predicting the observed base
rate.** With no rain observed at all, that baseline scores a perfect
zero -- there is nothing to be better than, and the quantity is
undefined rather than bad. `skill()` answers `0.0` rather than dividing
by it, which is correct as arithmetic and prints as

    record: hourly @1h, rain skill 0.00 (n=40)

**That is the sentence for a forecast no better than knowing nothing,
and a band that correctly said it would stay dry every time earns it.**

Before sec 16.12 the case barely arose: a dry bucket was not scored at
all, so there was nothing to print. Afterwards it is the common case in
good weather -- which is the weather somebody is reading this line in.

So the record says the dry spell instead of scoring it:

    rain observed      rain skill 0.31
    none observed      no rain in 40

**Found by asking what my own change had made possible**, which is a
question worth asking after any fix that widens what gets computed. The
guard against dividing by zero was already there and correct; what was
missing was that a number which cannot be computed should not be
printed as though it had been.

Watched failing by printing the undefined skill as before, where the
test reports the exact line a reader would have seen.

### 16.19.1 And what it made possible in the corrector, which is nothing

The same question, asked one layer down and with a worse answer
available: rain is now scored through a dry spell, so an all-dry bucket
reaches the verification table, and the corrector reads its rain bias
from there. Does a week of fine weather teach it to subtract rain from
the forecast, so that the graph stops showing rain when rain is coming?

**No, and the reason is arithmetic rather than a guard.** A band that
said nought and was right forty times has a bias of nought, and
subtracting nought changes nothing. The harmful case needs a band that
KEPT forecasting rain while none fell -- and correcting that band is the
whole point of the corrector. Sec 12.10 had already settled that rain is
corrected independently and floored at zero; what it had not considered
is which buckets contribute, because before sec 16.12 the dry ones did
not exist.

**Pinned as a test rather than left as this paragraph**, because the
reasoning is not visible from either file and a later change that made
dry buckets contribute a spurious bias would be silent: the graph would
simply stop drawing rain, which looks like a dry forecast. Watched
failing by making the corrector subtract a fixed rate, where the test
reports "a dry spell has corrected real rain away: 0".

**Two layers, two answers, and only the first was a defect.** The
display was saying something false and is fixed; the corrector was doing
the right thing for a reason nobody had written down and is now pinned.
Asking the same question of both is what separated them -- and the
answer being "nothing" at the second layer is worth as much as the fix
at the first, because it is the layer where being wrong would be
invisible.

## 16.20 The movement gate answered only one of two questions

Sec 15.7.4 declines discovery when a fix has not moved a kilometre. It
is right about the question it asks -- can the list have changed because
I moved -- and that is not the only way a station list changes. Somebody
puts up a station, and **a reader who never leaves their garden would
never hear of it.** The gate made that permanent where it had merely
been likely.

So discovery also runs on the calendar: declined at the same spot while
the origin is fresh, accepted once it is a week old. One request in
seven days against a scraped key, unmeasurable beside the ordinary
cadence, and the list cannot go stale for ever.

**A zero stamp reads as "long ago" rather than "just now"**, which is
the safe direction for an origin written before the time was recorded:
one extra discovery, once.

### 16.20.1 It broke two tests, and they deserved it

`a_fix_that_has_not_moved_does_not_rediscover` and the window's wiring
case both seeded the origin with a hardcoded `1756900000` -- over a year
old. Under the new rule that is emphatically stale, so both correctly
began asking for a rediscovery and failing.

**The fixtures were conflating two questions**, which nothing revealed
until there were two. They are about movement, so they now stamp the
origin with the current time and say why, and both still fail when the
movement half is removed.

**Each half is guarded separately**, which is what makes them two
witnesses rather than one:

    calendar half removed   the weekly case fails, the movement cases pass
    movement half removed   all three fail

**This is the third time tonight that asking what a change made possible
found something**, and the only one where the answer was a gap rather
than a false alarm: the exit-code contract had no guard, the corrector
turned out to be right for an unwritten reason, and this one was a
capability quietly removed by a fix that was otherwise correct.

## 17. The Android background fetch

Asked for by the copyright holder 2026-09-05. **It works since sec
17.7** (2026-11-02): a periodic job runs the fetch itself, with the app
closed and no notification, and redraws the home-screen widget.
Secs 17.1 to 17.4 are how it got there, and two of their conclusions
were wrong: the ANR of sec 17.3 was not Qt's load time, and main() was
reached in sec 17.4. Both were one deadlock in Qt's service handshake,
read from the ANR's own stack in sec 17.7.

**The design was right and is worth keeping.** A Qt service runs the
same native library the activity does, with `--android-service` in its
arguments, so `main()` builds a `QCoreApplication` and fetches instead of
a window. That sameness is the whole point: the fetch archives, verifies
and queues the correction because those live in the feed rather than in
the window, so a service running it gets all three. The alternative was
a Java fetcher, which is what `GraphWidget` refused for the drawing and
would be worse here -- the parsing, the band precedence and the store
schema would all need keeping in step.

### 17.1 What Android allows, measured rather than assumed

**A background service cannot be started from the background.**
Measured directly:

    Background start not allowed: service Intent { ... FetchService }
    ... startFg?=false

The two ways round it are a foreground service, which costs a
notification, and a scheduled job -- the system starts the job, and a
job that is running may start a service. `FetchJobService` exists to be
that thing and does nothing else. It works: the job schedules
(`PERIODIC: interval=+15m0s0ms`), dispatches, and `startService` returns
without an exception.

### 17.2 Two faults found on the way, both real

**The service must have its own process.** Qt permits one
`QCoreApplication` per process and the activity's already has one, so a
service sharing it is started and never created -- `startService`
returning cleanly while `onCreate` never ran. `android:process=":fetch"`
fixes that, and the process then appears within four seconds.

**And it must reach its event loop before doing any work.** Qt's Android
loader waits for the application to reach `exec()` before letting the
service's `onCreate` return. The first version fetched and returned
without ever reaching one, so `onCreate` blocked for the length of a
fetch. A zero-delay timer inside `exec()` satisfies the loader
immediately and does the work in the loop it was waiting for.

### 17.3 And then the limit that is not ours to fix

With both faults fixed the service still dies:

    E ActivityManager: ANR in se.vibes.bbq_predictor:fetch
    I ActivityManager: Killing 25383:...:fetch (adj 0): bg anr

Some thirty seconds after the job starts it. The conclusion drawn here
was that **loading Qt Core, Network and Sql into a cold process is more
than a background service is given**. That was wrong: the main thread
was parked in Qt's service handshake, which a plain QCoreApplication
never releases, at 0% CPU (sec 17.7).

**What would work is a foreground service**, which gets a far longer
allowance and costs a notification every fifteen minutes for a weather
applet nobody asked to be notified by. That is a decision about what the
program shows its reader rather than a fix, so it is the holder's.

**So nothing is scheduled.** The plumbing is committed and inert: the
services are declared, `bbq_schedule_background_fetch()` exists, and
nothing calls it. Shipping the schedule meanwhile would spawn a process
that ANRs every quarter of an hour -- worse than the gap it was meant to
close. The job scheduled during testing was cancelled on the device, and
a launch of the shipped build registers none.

**The gap it was meant to close is still there**, and sec 15 already
closes it on any machine that stays up: the systemd timer fetches every
five minutes into an archive that is now readable. A phone that wants a
current widget without a notification wants that server's picture rather
than one of its own, which is sec 15.5's question arriving from the
third direction tonight.

### 17.4 The foreground service, which fixed the ANR and not the feature

Instructed by the copyright holder 2026-09-05, having been told what it
would cost. It was built: a notification channel at IMPORTANCE_LOW so it
is shown and silent, `startForeground` called at the very top of
`onCreate` BEFORE Qt loads, `FOREGROUND_SERVICE` and
`FOREGROUND_SERVICE_DATA_SYNC` declared, and
`android:foregroundServiceType="dataSync"` on the service.

**The foreground half works, and dumpsys says so rather than the
absence of a complaint:**

    isForeground=true foregroundId=2
    foregroundNoti=Notification(channel=bbq-predictor-fetch ...)

So `onCreate` runs, the claim is accepted and the notification posts.

**The ANR is gone, and shortening the fetch is what proved the cause.**
The background version died with `Reason: executing service` at the
process's own 0.2% CPU -- waiting, not working. Dropping the service's
fetch timeout from thirty seconds to ten removed it. Duration was the
cause, which the CPU figure had already implied and the experiment
confirmed.

**And the feature still does not work.** `main()` is never reached: the
service logs nothing, not even the station it was about to fetch for,
and the archive's mtime does not move across a forced run.
`executeNesting=3` with the service thirty seconds in says where it is
stopped -- inside `super.onCreate()`, which is Qt's loader.

**Superseded by sec 17.7**, which found what was below it: the
handshake waits for a QAndroidService that this program never built.
What follows is the record as it stood. **That is below anything in
this project.** Qt's Android service
initialisation does not complete here; every part that is ours -- the
job, the foreground claim, the separate process, reaching `exec()`
before working -- has been shown to do what it should.

**So it is still not scheduled**, and the reason has moved rather than
gone: a notification every fifteen minutes for a service that fetches
nothing is worse than the gap. The job scheduled for testing was
cancelled and none is registered.

**What the next attempt should do first**, so nobody repeats this
evening: get Qt to say anything at all from inside the service. Every
diagnosis here turned on making something visible -- the job's own log,
`dumpsys activity services`, the ANR reason, the CPU percentage, the
archive's mtime -- and the one thing never obtained was a word from Qt
in that process. `qWarning` reaches logcat and was added for exactly
that and printed nothing, which is itself the finding: the loader stops
before any Qt code of ours runs.

**And one hypothesis is already eliminated, which is the first anybody
would try.** The obvious suspicion is that `androiddeployqt` injects
metadata into the ACTIVITY that the loader needs and the service lacks.
It does not. Read out of the packaged manifest rather than assumed:

    android.app.lib_name          activity and service
    android.app.arguments         activity and service
    android.app.background_running  service only

The activity carries nothing the service is missing. Whatever stops the
service is not a metadata gap, and Qt logs nothing on the way -- not
even a `dlopen` failure -- while Android reports only
`Timeout executing service`.

### 17.5 The option gate had a blind spot, and my own change walked into it

`--android-service` is an option the program accepts. The manual page
did not mention it and `tool/man_options.py` said twenty-one options
were documented both ways, which was true of the twenty-one it could
see.

**It could not see this one by construction.** The gate matches flags
read through `option_value(arguments, ...)` or `arguments.contains(...)`
-- deliberately, so that any string shaped like a flag in a message does
not become a finding (sec 15.10.2). The service entry is read straight
from `argv` with `qstrcmp`, and it has to be: deciding it is what
decides whether an application object is built at all, and the
`QStringList` the other two forms need does not exist yet.

So the gate reported a clean sweep while the program had grown an option
it had never heard of. **That is the exact failure it exists to prevent,
arriving through a shape nobody had thought of** -- and it arrived two
commits after the gate was written, from the same hands.

The pattern knows the `argv` form now, and the option is documented as
what it is: passed by the Android manifest rather than by a person,
working anywhere, with `--fetch-once` named as the thing to type
instead.

**The general lesson is about scope rather than regex.** A gate that
matches how something is *written* is exact and narrow, and its
narrowness is invisible from a green result: it reports on the shapes it
knows and says nothing about the ones it does not. The remedy that
worked here was not a looser pattern but a second known shape, added the
moment one appeared -- and the way it appeared was somebody writing
code, not somebody auditing the gate.

### 17.6 Asking the other gates the same question

Sec 17.5 was a gate blind to a form nobody had taught it. That is a
question worth putting to the rest of them rather than waiting for each
to be caught out, and three of the four came back clean:

    palette contrast   22 colours assigned, 22 parsed -- none invisible
    signal listeners   the Q_SIGNAL form is not used anywhere here
    exit codes         a latent fault, below

**The palette and signal answers are worth as much as a find**, because
both gates could have had the same hole and neither does: every colour
in the palette is written `QColor(0x..)`, and every signal is declared
in a `signals:` block. Recorded so the next person does not re-derive
it.

**The exit-code gate was right by accident.** `returns_of` sliced from
the function's name to the END OF THE FILE, which gave the correct
answer only because `bbq_wu_fetch_once` happens to be the last function
in it. Made real by appending a helper returning 5:

    unbounded parse sees: [0, 1, 2, 3, 5]

It would then have insisted the manual page document an exit code the
program cannot produce, and the fix would have been to edit the manual.
**A gate that is right by the accident of where somebody put a function
is one commit from being wrong without anybody touching it.**

It is bounded to the function now, and the demonstration is the test:
with the helper present it still reports `[0, 1, 2, 3]`.

**Both remaining limits are written into the tool rather than left to be
discovered.** It sees integer literals, so a `return outcome;` inside
that function would be invisible -- which is the reason the unit and
the manual are both checked against the CODE rather than against each
other, since two documents agreeing while the program does something
else is the failure sec 15.10.2 exists for.

### 17.7 The handshake, and a job that does the work itself

**The deadlock, read from the ANR's stack.** On the API 33 emulator
(2026-11-02, Qt 6.12.0), the job scheduled and started the service, and
Android called an ANR thirty seconds later with the process at 0% CPU,
as sec 17.3 had seen. Reading `/data/anr` under `adb root`:

- the Android main thread in `QtServiceBase.onCreate` ->
  `QtNative.startApplication` -> `waitForServiceSetup`;
- Qt's thread past main(), in `startQtNativeApplication`'s
  `sem_wait(&m_exitSemaphore)`.

Logcat had "service fetching" and "main() returned 1", so main() ran
and the fetch ran. The cause is in Qt's source.
`waitForServiceSetup` takes a semaphore that only `setOnBindListener`
releases. Only QAndroidService calls that, from its event loop. Under
the QCoreApplication this program built, the release never came. When
main() returned, Qt queued `stopSelf` onto the main thread that was
still waiting. Both threads parked.

**The release comes before the application is built.** A
QAndroidService is only a QCoreApplication, and drawing the widget's
picture needs widgets, so the service builds a QApplication instead.
Built first, it hung: its clipboard registers on the Android main
thread, which was still in the handshake. Called before construction,
the private but exported `QtAndroidPrivate::acuqireServiceSetup(0)`
and `setOnBindListener` release it at once. The listener returns no
binding, since nothing binds. Measured: a QLabel rendered in that
process with 356 dark pixels, the fetch ran, and the process ended
with no ANR. This needs `QT += core-private` on Android.

**No service can be started from the background.** With the deadlock
gone, a forced run of the job while the app was killed was refused
both ways:
- `startForegroundService` threw ForegroundServiceStartNotAllowedException
  (Android 12 and later);
- a plain `startService` logged "Background start not allowed ...
  startFg?=false".

Sec 17.1's measurement had the app recently in front. So the job does
the fetch itself. `FetchJobService` runs in `:fetch` and carries the
three meta-data entries the service had. `BbqJobLoader` sits in Qt's
own package, `org.qtproject.qt.android`, because the loader calls are
package-private. It is QtServiceBase's onCreate and onDestroy, copied,
so a Qt upgrade that renames them fails at compile time. main() calls
`FetchJobService.fetchDone()` when it is finished. The job then ends,
and its onDestroy exits the process, since Qt cannot start in it twice.
**FetchService, its notification channel and both foreground
permissions are gone**: a job runs for up to ten minutes and needs no
notification. That removes the cost the holder accepted in sec 17.4,
and nothing else depended on it.

**The widget follows the fetch.** `fetch_once`'s `after_round` hook
draws the picture through `bbq_write_widget_picture_from`. That builds
a graph, gives it what the window keeps across launches (interpolation,
rounding, steadiness and theme) and the corrected band, and draws it
the way the window does. It draws whatever the round's verdict, as the
window does. The fetch timeout is back to thirty seconds: sec 17.4's
ten was an experiment against the wrong cause.

**Measured, with the app killed and the picture deleted** (emulator,
API 33, x86_64, which needed `tool/build-openssl-android.sh x86_64`):

    fetch job: starting
    bbq-predictor: service fetching for station 'ISTOCK877'
    bbq-predictor: service fetch returned 1
    fetch job: done
    main() returned 1

`widget.png` came back, 12 kB, drawn by the `:fetch` process. The home
screen showed the curve, the rain band and the axes. No `:fetch`
process was left behind, and there was no ANR. The 1 was the world, not
the code: the station answered 204, Open-Meteo answered 503, and the
first band began ten seconds after now, so the reading was "--".

**The service's report is a file now.** fetch-once writes to stdout and
stderr, which an Android app sends nowhere. Both are redirected to
`files/fetch.log`, on one descriptor, truncated by each run:

    adb shell run-as se.vibes.bbq_predictor cat files/fetch.log

**The window schedules it**, once its feed is running, on every launch.

**Left to the scheduler**, the job ran on its own at 15:48, one period
after a forced run moved its window: "fetch job: starting", "service
fetch returned 3" (the station still silent), "fetch job: done". It
redrew `widget.png`, left no `:fetch` process and raised no ANR.

**Not measured:** the Fold (API 35, arm64, One UI, whose battery rules
are the likeliest to defer or drop the job), and a period while
Android's battery optimisation defers jobs.

### 16.21 The widget picture was drawn whether or not anybody wanted it

`bbq_write_widget_picture` ran on every composite change: a full render
of the graph at twice widget size, a PNG of some 120 kB, written and
renamed. Every five minutes, for the life of the applet.

**`GraphWidget.refresh()` has always checked whether a widget is
placed** and declines to broadcast when none is -- which saved the
broadcast and none of the work. The check was in the right place for
what it was for and the wrong place for this.

Asked first now, through the same `getAppWidgetIds` the broadcast uses.
Measured on a phone with the provider registered and no widget on any
home screen: after a full launch and fetch, `files/widget.png` does not
exist. Before, it did.

**A reader who adds the widget later sees its empty state until the next
fetch.** That is a few minutes and is exactly what the empty state says:
"open bbq-predictor once".

### 16.21.1 The first version declined on not knowing, which is the fault this project keeps finding

`anyPlaced` returned false for a null context or a null manager -- and
false means "do not draw". A question that could not be put was being
read as the answer no.

**The costs are not equal, which is what decides it.** Guessing yes
wastes a render every five minutes while the applet is open. Guessing no
breaks the widget silently: somebody who had added it would watch the
empty state for ever with nothing to say why. Silent is the half that
matters.

So not knowing answers yes, on both sides of the JNI call, and a null id
array is treated as the question failing rather than as an empty answer.
It is the same asymmetry and the same answer as the backfill's "not
knowing means ask" in sec 15.7.1, and the third time this session that
an early return has had to be turned round.

~~**What is not verified is the positive path**, and it is worth saying
rather than implying: no widget has been placed on either phone all
evening, so "it still draws when one exists" rests on `anyPlaced` using
the same call `refresh()` does, not on having seen it. Placing one is
the test.~~ **Verified in sec 16.22**, which is where the test the last
sentence asked for was finally run.


### 17.10 The widget puts the job back after a restart

Read on the Fold 2026-12-11. Until its restart on 2026-12-08 the job had
run with the app closed every 7 to 17 minutes of an evening the phone
was in use. After the restart there was no job at all, and the widget
had stood still for three days.

**In power saving it waits, awake or asleep**, which answers sec 17.7's
open question about One UI. That night, charging, with power saving on,
the job was due and its network refused (`blocked=APP_BACKGROUND|OEM_DENY`,
as for 12 other apps). Setting the app's battery use to *Unrestricted*
in Android's settings is the way round it, and sec 17.11 has the app say
so.

The job is not persisted, since that needs RECEIVE_BOOT_COMPLETED, and
this was accepted as costing "a single launch". It costs every fetch
until somebody opens the app, and the widget is there so that nobody has
to. Android sends every placed widget an update after a restart, so
`GraphWidget.onUpdate` schedules the job when none is pending. No new
permission, and nothing for a phone without the widget, where the next
launch schedules it as before.

Only when none is pending: the fetch itself ends by updating the widget,
and scheduling the id of a running job stops it.

Measured on an API 33 emulator, the widget placed and the phone
rebooted: "none pending, scheduled by the widget", and the job waiting,
with the app never opened. Forced, it fetched, drew and ended
normally, still scheduled.

### 17.11 Power saving is said, with the way round it

The holder's Fold has power saving on for good, and there the job's
network was refused all of one night, awake and asleep. The widget then
moves only when the app is opened, and nothing said why or what to do.

The window says it, in one line under the verdict, when a widget is
placed, power saving is on and the app's battery use is not set to
Unrestricted. One button opens the app's page in Android's settings, the
other ends it for good. Asked again each time the app comes to the front,
so allowing it takes the line away. A direct request to be exempted needs
a permission that Play grants to few, and is not made.

### 17.8 The eglSurface wait beerssh found does not reach here

From beerssh (inbox 20261107T1712Z): with `background_running` true,
Qt 6.12's main thread can block with no timeout in
`QAndroidPlatformOpenGLWindow::eglSurface()` while the activity is
stopped. A queued Active state makes Qt repaint a window whose surface
the Suspended state has just destroyed. beerssh reproduced it about once
in 12 cycles on API 36 and fixed it with a watchdog (its a4b401b).

**Here `background_running` is set only on `FetchJobService`**, which
runs in `:fetch` and shows no window, so there is nothing to repaint and
nothing to wait for. The activity keeps Qt's default, so the condition
is absent there too. Recorded so that adding `background_running` to the
activity, for any reason, is known to bring this with it.

The other beerssh message (20261113T0600Z), on the kit updated in place,
is what sec 11.15 acts on.

### 17.9 The process is killed, since exit() crashed on Android 17

From hull (inbox 20261202T2355Z): on an AOSP Android 17 phone every
fetch ended with a SIGSEGV at address 0 in ART's "Jit thread pool", on
x86_64 and arm64, 45 ms after the fetch returned. Nothing was lost, since
the work was done by then, but Android logs a native crash per fetch,
every quarter of an hour.

**exit() runs every static destructor while ART's threads still work.**
It was called from two places, and stopping one was not enough:

- `onDestroy` called `System.exit(0)`, copied from QtServiceBase. It
  kills the process now.
- Qt's own thread calls `exit(ret)` once `main()` has returned.
  `QtServiceBase` is not what runs here, so Qt takes its embedded path
  and terminates itself at once. `QT_ANDROID_NO_EXIT_CALL`, which Qt's
  own embedded loader sets, turns that off, and `main()` sets it for the
  fetch.

Measured 2026-12-10 on a Cuttlefish phone of the same build (16968706,
x86_64), the job forced with the app in front:

    before                          3 crashes in 3 fetches
    killed in onDestroy alone       2 in 6, those two ending
                                    EXIT_SELF status=2, the fetch's own
                                    return code
    both                            0 in 7, every one SIGNALED status=9

A kill skips flushes, so what matters has to be down before `fetchDone`:
SQLite's commits are, the picture is renamed into place, and
`fetch.log` is flushed by hand. With a station set the log was whole to
its last line. **`qApp`'s destructor runs as before**, since `main()`
still returns; only the statics' are skipped.

## 16.22 The widget was placed, and the picture was the wrong size

The positive path sec 16.21.1 left open was finally exercised: a widget
put on the cover-screen home page, bound as `[9] id=27` against the
launcher's host, with `files/widget.png` written beside it. `anyPlaced`
answers yes when one exists, which until then rested on it using the
same call `refresh()` does.

**And the picture in it was a smear.** The graph drew: the curve, the
samples, the corrected band, the now-marker, the grill window. Every
piece of text in it -- the readout, the `bias-corrected` caption, the
axis labels -- was illegible.

**The cause was a comment in this tree that said the opposite of what
happens.** The picture was rendered at 1000 by 440 with the reasoning
recorded beside the constant: *renders at twice that so it stays sharp
when a launcher scales it up*. Measured, this launcher scales it **down**
-- the placed widget is 440 by 195 physical pixels on the cover screen,
so every glyph was minified by about two and a third.

The sentence was not wrong about arithmetic. It was a **guess about
somebody else's software written in the voice of a fact**, and it sat
next to the constant it justified for as long as nobody looked at a
placed widget. A guess with a reason attached reads as a measurement,
which is `evidence.md`'s *a number that arrives already corrected is the
one nobody re-checks* in its cheapest form: nothing here had ever
rendered at widget size, so there was no run in which the claim could
have been contradicted.

**The lesson is the direction, not the factor.** The failure was not
"too small a render", which is what an author worrying about sharpness
would have expected and guarded. It was too large a one, and a scale
factor is a ratio whose denominator belonged to a program this tree does
not own.

## 16.23 Its own size, a transparent ground, and the tray's number

Three changes, and the first is the one the others depend on.

**Ask how big the widget is rather than guessing.**
`GraphWidget.wantedWidth` and `wantedHeight` read
`OPTION_APPWIDGET_MIN_WIDTH` and `MIN_HEIGHT` from the host's own
options bundle. In **dp**, deliberately: Qt's logical pixel is a dp
here, so a graph resized to those and rendered at the device ratio comes
out at the widget's real pixel size and every glyph is drawn at the size
the font designer meant. Measured on the device the answer is 295 by 84
dp, and the file is 885 by 252 -- against 1000 by 440 before, so the
picture is *smaller* and legible where it was larger and not.

Both or neither. A width from Android with a fallback height would be an
aspect ratio nobody chose, and the launcher would letterbox or crop it.
An answer outside 60 to 2000 dp is not believed; the fallback is 440 by
190, which is what a phone will not have to shrink much.

**Draw nothing behind it.** `bbq_forecast_graph::set_opaque_background`
turns off the ground fill in `paintEvent`, and the picture is rendered
into an ARGB image filled transparent, so the wallpaper carries the
ground. The plates the graph already draws behind its own axis labels
are what keeps those legible over an unknown wallpaper -- they were
there for the on-screen case and they pay for themselves here.

**Put the temperature over the top**, large, which is what a widget is
for. It is `bbq_tray_icon::reading_label`, extracted from the tray and
made static rather than reimplemented: "which band owns this instant and
does it carry a temperature" is one question, and a second copy of it
would be a second thing to be wrong. Outlined for the reason the tray's
number is outlined (sec 4.3), and the reason is stronger here -- the
tray sits on a panel whose colour is merely unknown, while this lands on
whatever wallpaper somebody chose. This is `harmonization.md`'s rule
about a surface owning none of its ground, met by a light halo under a
dark fill rather than by picking a side.

### 16.23.1 The corners are not free, and today's data cannot tell you

Drawn top-right first, over the rain gutter's `10 mm/h` plate. Top-left
is the temperature axis's `22 C`. It is centred along the top now,
because that is the one place free **whatever the weather does**: the
axis labels are pinned to the corners by the graph's own layout, and the
curve cannot reach the top edge because the scale keeps headroom above
its warmest sample.

**A corner that happens to be empty in today's data is not a free
corner.** It is a collision waiting for a warmer afternoon, and it would
have arrived long after anybody connected it to this change.

### 16.23.2 Watching the ground fail

`test_view::the_ground_is_painted_unless_it_is_turned_off` renders the
graph into a transparent image twice and reads the alpha of a corner the
plot does not reach: opaque with the fill on, clear with it off.

**Both directions on purpose.** Asserting only the transparent case
would pass against a graph that had stopped painting a ground at all --
the same defect seen from the window's side, where it shows as the
previous frame smeared under the curve. Sabotaged by removing the
condition so the ground is painted regardless, the test fails on exactly
that assertion:

    FAIL!  : the_ground_is_painted_unless_it_is_turned_off()
       Actual   (qAlpha(clear.pixel(corner))): 255
       Expected (0)                          : 0

**And a probe on the device had the same shape of fault, caught the same
way.** Waiting for a fresh picture with a loop that stops when
`files/widget.png` exists matched the *old* file instantly and reported
success in ten milliseconds. An existing artifact and a newly written
one are indistinguishable to a test for existence. Deleting it first is
what makes the wait mean anything -- `evidence.md`'s *a passing check is
not evidence until you know it checked something*, arriving through a
one-line shell loop.


## 16.24 Bigger, and what that answered on its own

The provider asked for four cells by two. It asks for four by four now,
and the placed widget was dragged to five columns by four rows -- 337 by
433 dp, taller than it is wide, which for a wide plot is not the shape
anybody would have designed for.

**It is better anyway, and not for the reason expected.** The graph
drops furniture it has no room for, so a one-row strip showed the top
temperature label and nothing else. At four rows it draws the time axis
(`CEST`, `Sun 14:00`), the colour scale bar, and *both* ends of the
temperature range -- `22 C` at the top and `9 C` at the bottom.

That matters because the complaint the resize was meant to answer was
that the scale was hard to read, and the fix turned out to be height
rather than anything about labels: the graph already knew how to say
what its axes meant and had been given nowhere to say it. **A layout
that degrades gracefully hides the fact that it is degrading**, which is
the same shape as a gate that skips rather than fails.

`onAppWidgetOptionsChanged` redraws on a resize so the host rebinds at
the new shape. The picture itself is still the old size until the
application next renders one -- it is the app that draws, and it may not
be running -- so the launcher scales what is there for a few minutes.
Deliberately not a fetch: a resize is a gesture somebody repeats a dozen
times while settling on a size, and a network round trip per drag is a
poor trade for being sharp a few minutes sooner.

### 16.24.1 Scrolling and scaling it are not available, and will not be

Asked directly: can the widget be panned and pinched the way the
in-window graph is. **No, and not by trying harder.**

A widget is `RemoteViews`. The launcher hosts it in its own process and
accepts a fixed set of view classes -- `FrameLayout`, `LinearLayout`,
`RelativeLayout`, `GridLayout`, `TextView`, `ImageView`, `Button`,
`ListView`, `StackView` and a handful more. `ScrollView` is not among
them, and no drag or pinch is ever delivered to this application.

What *is* possible is discrete: a tap fires a `PendingIntent`, so
buttons that shift or zoom the rendered range could be drawn into the
widget. It is recorded as possible and not done, because the picture is
drawn by the Qt application: a button press would either wake it or find
it dead, and a control that works or does not depending on whether an
unrelated process happens to be alive is worse than no control.

**So the widget is a glance and the window is the instrument**, and the
tap that opens the application is the whole of the interaction it should
have. Sizing it is the one adjustment available, and sec 16.24 is why
that turns out to be enough.

### 16.24.2 A share of the only dimension that had ever varied

The number was a quarter of the picture's height. On a strip one cell
tall that reads from arm's length; dragged to four rows it became a
numeral 108 dp high lying across the curve.

**The rule was not wrong, it was under-specified, and nothing could have
shown that while only one dimension moved.** Height was the only thing
that had ever changed, so a share of height and a share of the picture
were the same rule -- and they stopped being the same rule the first
time somebody dragged a corner sideways.

It is the smaller of a quarter of the height and a tenth of the width
now. On the strip the height rule still decides and nothing changed; on
a tall block the width rule takes over. Both scale, so a tablet gets a
bigger number rather than a constant somebody would have to come back
and revisit.

**The general form is worth more than the fix**: a proportion taken
against one dimension of a thing that can vary in two is a constant
waiting to be discovered, and the discovery happens the first time the
other dimension moves -- long after the code was written and reviewed.

### 16.24.3 The XML comment mistake, gated on the third occurrence

`--` inside an XML comment is illegal, which nothing about writing prose
suggests. It has been committed three times in this project, and each
time it arrived as an aapt2 parse error minutes into an Android build,
naming a *copy* of the file in a generated directory rather than the one
in the tree.

`tool/xml_gate.py` parses every XML file this project owns and is in
`make style`, so it costs a fraction of a second and fails in the tree
where the file is. A parser rather than a pattern, because the double
hyphen is only the instance that keeps happening -- an unclosed tag, a
stray ampersand and a mismatched quote cost the same minutes and are
found by the same call.

It carries its control inside it, per `evidence.md`: a comment with a
double hyphen is parsed *before* any real file, and a good one after. If
the library ever stopped rejecting the first, every real file would pass
and the gate would report a clean sweep -- so it refuses to report at
all rather than report vacuously. It also refuses an empty file list,
which is the other way a sweep of this shape reads as a pass.

Sabotaged by putting the hyphens back into
`android/res/xml/bbq_widget_info.xml`, it names the file, the line and
the column and exits 1.

**The directories it looks in are listed rather than globbed.** A
directory added later is invisible to the gate until somebody names it,
which is a gap that can be found by reading; a wildcard that swept a
build tree would fail on generated files nobody owns, and would be
switched off rather than fixed.


## 16.25 A translucent scrim, and the clamp that makes it honest

Fully transparent read well on a plain wallpaper and badly on a
photograph: the curve competed with whatever was behind it, worst
through the middle of the plot. Fully opaque is a slab on somebody's
home screen. The picture is filled with the graph's own ground at alpha
0.85 now, so the wallpaper shows through and the card still holds
together.

**The scrim buys more than a look, and that is the point of it.** It
BOUNDS the ground. Whatever the wallpaper is, the composite lies between
the scrim over black and the scrim over white, so this program can now
NAME the ground it is drawing on -- which is the precondition
`harmonization.md` sets before a program may draw onto a ground it does
not own. Transparency alone had no such bound: the ground was whatever
photograph somebody had chosen, and nothing could be said about it.

For a dark scrim the palest composite is the worst case, because
contrast against a fixed ink rises as the ground moves away from it.
Measured, with `#16181a` at 0.85:

    worst ground (scrim over white)   #393b3c
    WU red as designed                #d5202a   2.18:1   fails
    drawn in the widget               #e55058   3.01:1   clears
    the same red over black wallpaper           4.93:1

`bbq_ensure_contrast` walks an ink away from the ground in HSL until it
clears the floor. **HSL rather than a lerp towards white**, because
interpolating to white desaturates, and a temperature curve that loses
its red on the way to being legible has been made legible about nothing.
It walks in steps of one part in 255 rather than jumping, so the colour
stays as close to the one somebody chose as the floor allows -- 3.01:1
above, not 4:1.

### 16.25.1 Which inks, and why the answer was already written down

The clamped set is exactly the pairs `tool/palette_contrast.py` holds to
the floor, plus the now-marker that gate lets under by two hundredths on
light. That exception was allowed as a rounding difference *against the
palette's own background*; against a ground this program did not choose
it is not a rounding difference, so the widget lifts it.

Grid lines and band shading are deliberately outside the set. They are
furniture, and **furniture that clears a text floor is furniture
competing with the data** -- a clamp applied to everything would have
made the graph worse while passing every check aimed at legibility. The
test asserts they are unmoved in the same breath as asserting the curve
moved.

### 16.25.2 It is off in the window, and that is the whole doctrine

Weather Underground's red is a measurement of their chart rather than a
decoration (sec 3.8.2), and sec 10.4 kept the measured colours in both
schemes on purpose. Clamping them would undo that.

So `set_contrast_ground` takes an invalid colour as "off", which is the
default and what the on-screen graph uses: there the ground IS the
palette's own background, and the colours were chosen against it. The
clamp exists only for the picture drawn onto a wallpaper.
`harmonization.md` allows exactly this and no more -- a program may
follow a ground it did not choose ONLY if it clamps against that ground
at draw time.

The palette is rebuilt from the theme on every change rather than
clamped in place, because a clamp applied to an already-clamped colour
would ratchet, and the widget renders every five minutes.

### 16.25.3 The arithmetic is checked against something this tree did not compute

`bbq_contrast_ratio` is the gamma-correct WCAG form, not the Rec.709 sum
`theme.cpp` uses to decide whether a desktop is dark.
`harmonization.md` settles that the two are interchangeable for a
background against its own foreground -- they disagree only below about
2.8:1, and a readable pair clears 3:1 -- **and it says in the same
breath that the caveat travels with the rule.** This is the case it
names: a ratio measured against a floor, where the arithmetic is the
answer rather than a tie-break.

Three published values check it, none of them this code's own output:
black on white is 21:1, a colour on itself is 1:1, and `#767676` on
white is 4.54:1. The third is the one that earns its place -- a version
using a plain weighted sum instead of the sRGB transfer function answers
about 3.0 for it, so it separates the two luminances where the first two
do not.

The palette test asserts a **relationship** rather than the lifted red:
the curve must clear the floor against the ground, whatever colour that
takes. Pinning `#e55058` would go stale the first time WU's measured
colour was re-measured, and would say nothing about whether the clamp
had run. Sabotaged so the clamp loop does nothing, two tests fail on
exactly that.

### 16.25.4 A value I derived, corrected, and had been right about

The test's ground is written out as `#393b3c`. Reviewing it I decided
that was an invented value -- the scrim over white -- recomputed it in
my head as `#393a3c`, and rewrote the comment to say the first draft had
typed a value one off the real one.

**It had not. `#393b3c` is correct, and the arithmetic in my head was
not**: `0.85 x 24 + 0.15 x 255` is 58.65, which rounds to 59 and not 58.
So a correct value was very nearly replaced by a wrong one, and the
comment justifying the change would have recorded a mistake that never
happened -- a false claim about history, which is the kind nothing later
can catch.

What caught it was running the arithmetic rather than doing it: the
`python3 -c` beside the edit disagreed with the edit. **The rule about
reading identifiers rather than completing them applies to values you
are correcting, not only to values you are writing**, and the moment of
correcting one is when confidence is highest.

It did leave one real finding. The widget's own composite used `int()`,
which truncates, so its "worst" ground was up to one level darker than
the real worst -- a bound that is not quite a bound, wrong in the one
direction a bound must never be wrong in. It rounds now.


## 16.26 Lighter, and the question that stopped discriminating

Asked for more wallpaper. The scrim is 0.75 rather than 0.85, so a
quarter of the wallpaper carries rather than a sixth.

**The obvious check does not decide it.** Sweeping the alpha and asking
whether the clamp still reaches the floor, the answer is yes at every
value down to 0.5 -- the walk simply goes further. So "is it still
legible" separates nothing, and a decision resting on it would have been
a decision resting on a check that could not fail.

What moves is **how far the colours have to travel**, and Weather
Underground's red is the one to watch because sec 3.8.2 says it is a
measurement rather than a decoration:

    alpha   wallpaper   worst ground   WU red drawn as
    0.85       15%        #393b3c          #e55058
    0.80       20%        #454648          #e86970
    0.75       25%        #505253          #ec8187
    0.70       30%        #5c5d5f          #ef989c
    0.65       35%        #68696a          #f3aeb2

0.75 is where a red is still a red. At 0.65 it is a pink that nobody
measured, and the widget would have stopped being a view of the same
data the window shows.

### 16.26.1 The bound has a precondition, and the sweep is what showed it

At 0.60 and below the sweep does something that is not a gradual loss:

    0.65   #d5202a -> #f3aeb2      lifted, pale
    0.60   #d5202a -> #580d11      DARKENED, nearly black

**The clamp reverses.** It walks away from the ground, and by 0.60 the
worst composite has passed the red's own luminance, so away is now
downwards. Nothing announces the threshold; the curve simply changes
character between one constant and the next.

Which means the sentence sec 16.25 rests on -- *the palest composite is
the worst case* -- is true only while the scrim stays on one side of
every ink it protects. That was an unstated precondition, true at 0.85,
true at 0.75, and false at 0.60. **An unstated precondition and one
nobody thought of look identical from outside**, and the next person to
want more wallpaper is exactly who would have met it.

`bbq_widget_scrim_is_bounded` states it, and
`no_wallpaper_can_get_between_the_scrim_and_an_ink` asserts it over both
palettes' real inks at the real alpha. Set to 0.55 it fails by name:

    #d5202a is not on one side of the scrim #16181a and its
    worst ground #7f8081

### 16.26.2 The control found the check ignoring its argument

The paired control constructs a scrim thin enough to be plainly
unbounded and expects a no. It got a yes.

`bbq_widget_worst_ground` was compositing with `scrim_alpha`, the file's
own constant, rather than with the alpha of the scrim it had been handed
-- correct for the one scrim `bbq_widget_scrim` builds and a lie about
every other. The predicate above would have reported every alpha safe,
including the ones the sweep had just shown are not, and the test it was
written for would have passed while proving nothing.

**A check exercised only on the value it was written for cannot notice
that it ignores its argument.** That is why the control constructs a
scrim rather than reusing the real one, and it is the argument for a
control that can fail the way the real thing fails rather than one that
merely fails.


## 16.27 The light scheme on a home screen, and what the clamp costs

Set `theme=light` on the phone and re-rendered. The white scrim at 0.75
over a dark wallpaper gives a pale card, and everything reads.

Measured from the picture rather than described from the screenshot:

    light worst ground (scrim over black)   #bfbfbf
    temperature    #d5202a -> #cc1f28    2.81 -> 3.01
    now_marker     #c88a00 -> #8a5f00    1.61 -> 3.07

**The now-marker is the visible cost.** Amber at 1.61:1 against a ground
that pale cannot stay amber, and the clamp walks it DOWN -- the ground is
lighter than the ink, so away from it is darker -- landing on a dark
olive. It is legible and it is no longer amber.

Worth connecting to something already written down:
`tool/palette_contrast.py` lets `now_marker` on light under the floor at
2.96:1, recorded as "a rounding difference rather than a legibility
one". That was true against the palette's own white background. Under a
scrim it is 1.61, which is not a rounding difference by any reading, and
**the exception was measured against the only ground that existed when
it was written.** The clamp moving it a long way is the system reporting
that, not misbehaving.

### 16.27.1 The cost the floor cannot see

**"Does it still clear 3:1" cannot say whether a scrim is too thin.** It
answers yes at every alpha down to 0.5, because the walk simply goes
further. A check that cannot fail over the range you are choosing within
is not a check you are choosing with.

What degrades is the DISTANCE travelled. Worst HSL lightness shift over
the protected inks:

    alpha    dark     light
    0.85     0.125    0.071
    0.80     0.180    0.094
    0.75     0.235    0.122     <- in use
    0.70     0.286    0.145
    0.65     0.337    0.169

`the_clamp_nudges_a_colour_rather_than_redesigning_it` holds it at 0.25,
which is not a round number picked to pass: it is the value that
separates the scrim in use from the next notch thinner. The assertion
means *0.75 is the thinnest scrim at which this is a nudge*, so thinning
it further is a decision taken with the test in front of you rather than
a constant somebody edits. Set to 0.70 it fails naming the colour:

    #d5202a became #ef989c, a lightness shift of 0.286

**The binding scheme is the dark one, which is not the intuition.** The
eye goes to the light scheme's olive marker, and the furthest-travelled
colour is Weather Underground's red on dark -- 0.235 against the
marker's 0.122, nearly double. A perceptual reading picked the wrong
outlier, and the arithmetic picked the right one; this entry was drafted
around the marker before the table was computed.

### 16.27.2 What was left open, and how it was settled

~~The amber now-marker on light is the one colour the scrim genuinely
costs. Three things could be done and none is this session's to
choose.~~ **Settled by the copyright holder: pick a light-scheme marker
that survives a pale ground.** Done in sec 16.28, and looking for one
found something else.


## 16.28 A marker with three grounds, of which one was ever checked

The light scheme's now-marker is `#805500`, a deep amber, in place of
`#c88a00`.

**Picking it was arithmetic, not taste, because the room turned out to
be small.** Against the widget's palest ground a marker cannot be lifted
into the clear -- reaching 3:1 from above would need a luminance of
1.663 and the scale stops at 1.0 -- so it has to go down. And every
colour dark enough lands in the temperature curve's own luminance band,
which is why the family was chosen on hue and the depth on measurement.

The depth is the lightest amber at that hue clearing 3.2:1 against the
**grill window**, which turned out to be the binding ground:

    ground                              #c88a00   #805500
    the plot, white                      2.96      6.53
    inside a grill window, #ffdbbf       2.28      5.02
    the widget's scrim over dark         1.61      3.55

The hue is the one the light scheme already had, 41 degrees, not the
dark scheme's 50. Keeping the family matters more than matching the
number: a marker that is yellow in one scheme and teal in the other
teaches two conventions for one thing. Teal was measured and is better
on every ground -- 7.41 on white, 4.03 on the scrim -- and was declined
for that reason, which is worth recording so it is not re-derived as an
improvement.

**And the clamp now moves it nowhere**, which is the test: it is drawn
`#805500` on the device, the palette's own value.

### 16.28.1 The plot has three grounds and the gate knew one

Looking for a ground the marker had to survive is what exposed this.
`tool/palette_contrast.py` checked every ink against `background` --
and the grill window shades a strip of that plot at alpha 80 wherever
grilling is good, so anything drawn there is read against a second
ground the gate had never seen. **A colour cleared against `background`
had been cleared against the easier case**, and on the dark scheme it is
much easier: an orange wash over near-black makes a warm brown.

Adding it found three under the floor, all dark, none of them the widget
and none of them new:

    temperature     1.89 : 1    the forecast curve inside a window
    stale_warning   1.89 : 1    the same colour
    corrected       2.24 : 1    the bias-corrected overlay

That is the WINDOW, not the widget -- the curve inside a good grilling
window has been hard to read on the dark theme for as long as both have
existed, and nothing said so because nothing asked. **The gate was not
wrong; its population was.** It is the shape `evidence.md` calls a
passing check that inspected the wrong thing: not vacuous, not broken,
simply answering about one ground where the code has two.

~~They are pinned in `GRILL_ALLOWED_UNDER` with their measurements and
the date, not because they are settled but so they cannot get worse
while somebody decides.~~ **Fixed in sec 16.29 and the waivers are
gone**, on the holder's instruction. The pinning did its job for the
hour it existed: it is what the fix was measured against.

### 16.28.2 Two controls, because one would have proved less

The gate's new half was made to fail twice, from different directions.
Putting `#c88a00` back:

    palette: now_marker on over_grill is 2.28:1 in the light scheme

and removing one waiver:

    palette: corrected on over_grill is 2.24:1 in the dark scheme

**The second is the one that matters.** The first shows the check can
speak about the colour it was added for, which is close to a
self-fulfilling test -- the change and its check were written together.
The second shows it speaks about a pair nobody was looking at, in the
other scheme, on the ground that was invisible an hour earlier. A gate
proved only against its own motivating case has been proved against the
case least likely to be missed.


## 16.29 The wash could not both be seen and be drawn under

Three inks failed against the grill-window ground on dark, and the worst
of them was the temperature curve at 1.89:1 -- **the answer this program
exists to give, least legible exactly where the answer is.**

**There is no alpha that fixes it.** The squeeze is arithmetic:

    alpha   band ground   red on it   band against the plot
      80      #5f3c22       1.89            1.83
      40      #3b2a1e       2.65            1.30
      25      #2d231c       2.97            1.16
      22      #2a221c       3.03            1.14

The curve needs 23 or under; at 23 the band is 1.14:1 against the plot,
which is not a band anybody sees. The reason is the dark ground itself:
at `#16181a` there is nothing below to move into, so a visible window
must be *lighter*, and lighter is exactly the direction that swallows a
mid-luminance red.

**So the wash stops carrying the signal and the edges carry it.** Two
rules at the window's boundaries, at full strength, drawn where there is
nothing behind them but the ground -- an edge has no legibility problem
because nothing is read against it. The fill drops to 22 and becomes
what it should have been all along: a tint saying "this stretch", not
the thing announcing it.

Drawn only where the boundary is real. A window running off the side of
the view has been clipped, and a rule at the clip would claim the window
starts where the screen does.

Measured on the device afterwards rather than assumed: the band ground
is `#261f1b` and the curve reads against it at **3.14:1**.

### 16.29.1 A number in two places is one more than can be kept true

The cap was a literal `80` in the painter and a literal `80` in the
gate. It is `grill_window`'s own alpha now -- `QColor(0xff, 0x8b, 0x33,
80)` on light, `22` on dark -- and the gate parses it from the same
line the painter reads.

That also retires a comment this file already had about a different
constant: *a constant beside the palette is a third opinion nobody set*.
The wash's strength was exactly that, sitting in a paint routine two
thousand lines from the colour it modified.

### 16.29.2 The gate refused my first number, and the second has margin

24 was the first value written down, from a sweep whose rows were
printed to two decimals. The gate refused it at 2.98:1.

23 also clears, at 3.018:1, and 22 was chosen instead. **A value and a
gate that agree to three decimal places agree about nothing**: one
rounding change anywhere in the chain turns the tightest legal value
into the loudest illegal one. 3.028 is not more legible than 3.018, it
is further from the edge.

### 16.29.3 What the gate's model assumes, and why it holds

The check composites ONE fill at the cap. Two overlapping windows would
stack, and the real ground would be darker than anything the gate
models -- so the model is only right if windows are disjoint.

They are, by construction rather than by luck: `close_window` in
`grill.cpp` runs off a single `open` flag in one scanning pass, so a
window is a maximal run and the next cannot begin before this one ends.
Checked rather than assumed, because the alternative is a gate that is
correct about a picture nobody draws.

### 16.29.4 Two controls, and the second is the one that proved the wiring

Putting alpha 80 back fires all three original findings. That shows the
check speaks -- and it was written alongside the change, so it is close
to a self-fulfilling test.

Removing the alpha argument entirely is the better control. The parser
then defaults to 255, and the LIGHT scheme fails on five pairs at once:

    temperature 2.21, corrected 1.86, day_divider 2.95,
    stale_warning 2.21, now_marker 2.80

That is the one that proves the gate is reading the alpha out of the
source rather than carrying its own copy -- which is the entire point of
sec 16.29.1, and the only control that could have caught the parser
silently ignoring the fourth argument.


## 16.30 Dashed, because the plot had run out of colours to be told apart by

The window's edges are dashed. There are three kinds of vertical rule on
the plot and only two axes to distinguish them on:

    now              solid    amber    #ffd400
    midnight         solid    white    #ffffff
    a window's ends  dashed   orange   #ff8b33

Amber and orange are one hue apart, so before this the only way to tell
`now` from a window boundary was to know which was which. **A difference
somebody has to be told about is not a difference the drawing makes.**

Dashes also survive the place colour does not. On the home-screen
picture a wallpaper shows through everything at a quarter strength and
the temperature curve is walked pale by the contrast clamp, so hue is
the least reliable channel there and shape is the most. The grid is
dotted rather than dashed, so all three styles stay separable.

It is drawn with a pen rather than a filled rectangle now, and the right
edge sits ON the boundary rather than a line-width inside it -- a pen
centres its stroke, so the offset the fill needed became an error.

**Not gated, and worth saying so.** The palette gate answers about
colour, and a dash that regressed to solid would pass everything here.
What makes that acceptable rather than an oversight is that it is
visible in the first screenshot anybody takes -- unlike the clipping
rule beside it, which only shows when a window runs off the edge of the
view and is ~~the thing in this block most likely to break unseen~~
**the thing in this block that was already broken, and was found the
moment somebody wrote the test (sec 16.30.1).**


## 16.30.1 The clipping was right and the thing above it was not

Asked for a test of the clipping. The test failed on its first run, with
474 orange pixels where none belonged.

**The guard was fine. The windows it was guarding were already wrong.**
The plot called `bbq_grill_windows(m_composite, zone, from, to, policy)`
with `from` and `to` being the VIEW -- and that function scans only what
it is handed, so a grilling window running past the edge of the screen
was closed AT the edge and reported as starting there. The boundary was
real by the time the guard saw it; the truncation had happened upstream
of anything the guard can inspect.

Three consequences, and the middle one is the worst:

- the edge rules were drawn at the screen boundary, which is precisely
  the claim the clipping exists to prevent;
- **the window's score and rank were computed from the visible part
  only, so scrolling changed how good the program said an afternoon
  was** -- the recommendation this program exists to make, moving with
  the scroll position;
- and the header, which scores over a fixed three days from now, could
  name a different window from the one the plot was shading.

It is scored over everything the composite covers now. On the device the
header and the shading agreed at *Sun 16:00 to 21:00* afterwards, where
before the same afternoon read 16:09 in one place.

**The general shape is worth more than the fix.** A view is a question
about data, and a function that computes over the range it is given will
answer the question rather than describe the data whenever the caller
passes a viewport. Nothing about the call site looked wrong: `from` and
`to` were in scope, correct, and about to be used for the drawing three
lines later.

### 16.30.1.1 The first sabotage passed, and that was the finding

Removing the clipping guards entirely left the test green.

A window whose start is far off-screen has an x coordinate thousands of
pixels outside the widget, and the painter discards it -- so the guard
was doing nothing in the case the test had chosen. **The absence it
asserted was produced by the painter, not by the code under test.**

The case the guard is for is the NEAR miss: a view starting two minutes
after the window does puts the boundary a few pixels left of the plot,
which is in the gutter -- on the widget, painted, beside the temperature
axis where nothing else is drawn. The test asks three views now, and the
second sabotage fails on exactly that one:

    467 edge pixel(s) with starting two minutes in, the start just
    off the plot

**A test that asserts an absence has to be shown the case where the
absence is hard**, and "far outside" is the case where every
implementation agrees.

### 16.30.1.2 Verified by hand on the device, in both directions

The suite renders offscreen at 900 by 400. The phone is a different
widget, a different plot rectangle and a real finger, so the fix was
also driven by hand: pan forward until the window's start leaves the
left edge, pan back until its end leaves the right.

Measured from the screenshots rather than looked at, since "no rule at
the edge" is exactly the claim an eye will grant too easily:

    panned forward, start off the left    end off the right
    rule columns    x = 99..102           x = 663..667
    orange in the 7 leftmost columns   0          0
    orange in the 7 rightmost columns  0          0
    ground at the screen edge       #261f1b    #261f1b out to x=837
    plain plot, for comparison      #16181a    #16181a

**The tint reaching the edge is the half that matters.** Zero rules
alone would also be produced by a window that had been truncated to the
view and then shaded nothing -- which is what the old code did. A band
that runs off the screen with no rule at the cut is the only pattern
that says the window continues and the drawing knows it.

One measurement error on the way, and it is this document's own
recurring one: a single sample at x=838 read plain, which looked like
the tint stopping short of the edge. It is not -- the band runs to 837
and 838 is past the plot. **A lone sample at a boundary is the cheapest
way to manufacture an absence**, and the edge of a rectangle is where
sampling once is most tempting.

## 16.30.2 A window's edges are the weather's, not the question's

The same defect one layer down, found while fixing the first.

`bbq_grill_windows` began its scan at `from`, so the instants it sampled
were a function of the question. Two callers ask about overlapping
ranges -- the header from now, the plot over the composite -- and they
sampled different tenths of an hour, so the same afternoon could be
reported up to ten minutes apart in two places on one screen, with which
way depending on the second the application happened to start.

The scan is snapped to an absolute grid now, rounding up so every
sampled instant stays inside the range asked about. Unsnapped, the test
fails by exactly the offset it passed in:

    Actual   (shifted.start_utc): 1600018137
    Expected (whole.start_utc)  : 1600018000

### 16.30.2.1 The fixture measured clamping and called it phase

The first version of that test used weather that was warm from its first
sample. So the window opened at the first instant anybody asked about,
its start was the QUESTION'S boundary rather than the weather's, and
moving the query start moved the answer -- for a reason that has nothing
to do with the scan grid.

It reported a failure the code did not have, and the fix was to the
fixture: five cold hours, so the window opens on a transition. The test
now asserts that before relying on it, because a fixture that has
quietly stopped exercising the hazard reads exactly like one that never
did.


## 16.31 The lens from the last bug, and what it found

The last three defects share one shape: **an answer that depends on the
question rather than on the data.** A window scored over the viewport, a
scan grid phased to the query, a proportion taken against the one
dimension that had ever varied. So the lens was every computation here
that takes a range, asked whether the range SELECTS or whether it
DECIDES.

**It came back almost empty, and the sweep is recorded so the next
person picks a different lens rather than this one again:**

    bbq_grill_windows       decided    fixed in sec 16.30.1
    bbq_corrected_forecast  selects    bias from the whole archive
    reduce(composite,..)    selects    per-column drawing, view-scoped
    series::range           selects    index lookup
    newest_observation      selects    a calendar day
    record_forecast's range selects    the composite's own span
    feed::set_view_range    decides    and correctly: it is a request
                                       for data to be loaded

One correction came out of it. `refresh_corrected` said it recomputed
"because the correction depends on lead time and lead time depends on
the view" -- and the code is right while the sentence is not. An
instant's lead is its own start against the issue time, and the bias
curves come from the whole archive; the view decides which instants get
a value, not what the value is. **The sentence read as licence for a
view-dependent answer**, which is the defect it sits three files away
from.

### 16.31.1 The lens's successor found more than the lens did

The grill window was a wash creating a ground. **There are three**, and
the one already fixed was the mildest:

    dark scheme          ground     worst ink
    grill (alpha 22)     #2a221c      3.03    stale_warning
    chance (alpha 60)    #163a47      2.35
    rain (alpha 120)     #214866      1.86
    chance+rain          #215a7e      1.44
    all three            #2a5e7f      1.35

The light scheme is better and not clear either: `corrected` reaches
1.73 over all three.

**And it cannot be fixed by dimming, which is the finding rather than
the numbers.** The grill wash alone leaves the curve at 3.03:1 on dark,
so there is no budget left for a second one -- searched over every
(chance, rain) pair down to alpha 5, nothing clears 3:1 with all three
present. Washes COMPOSE, and a floor met by each of them separately is
not a floor met by the drawing.

**So sec 16.28.1 undercounted its own finding.** It said the plot has
three grounds and the gate knew one. The plot has eight, and the gate
now knows all of them.

### 16.31.2 A table, not an ignore list

Waiving this per ink would be thirty-four entries, and **a gate carrying
that has been switched off by instalments**. `WASH_WORST` records one
number per combination instead -- the worst ink over that ground, and
which ink it was -- with the gate reporting the split rather than
averaging it: three combinations clear the floor, eleven are held at
their measured worst.

Entries at or above 3:1 are a real pass. Entries below are a **tripwire**
carrying the date, not an endorsement: the gate's job there is to refuse
to let the number get worse while the fix is decided. A combination with
no recorded worst is an error rather than a skip, so a fourth wash
cannot arrive unmeasured.

Controlled twice. Raising the rain wash from 120 to 150 fires on all
eight affected combinations across both schemes; deleting one row fires
`no recorded worst for chance+rain in the dark scheme`.

### 16.31.3 What would fix it, and whose it is

The temperature curve is drawn over grounds **the drawing itself
creates** and cannot predict -- which is the map-label situation this
project has already met twice and answered the same way both times: the
tray number and the widget's number are outlined, because the panel and
the wallpaper are not theirs to know.

Giving the curve a thin halo in the plot's own background colour would
put a known ground under it whatever the washes do, and would leave
Weather Underground's measured red exactly where it is. It is not done
here: it changes how the primary data element is drawn, on every
screenshot and in the widget, and that is a look rather than a bug fix.

The alternatives, so they are not re-derived as improvements: dimming
cannot work, as above; drawing the curve before the washes would put the
data under its own annotation; and a per-wash floor is what the numbers
already show is unreachable.

### 16.31.4 My own number was wrong in the table I wrote to hold it

The first version of the tripwire recorded the light scheme's worst as
2.06 -- the TEMPERATURE over all three washes, read off a table whose
rows I had scanned for the ink I was thinking about. The worst is
`corrected` at 1.73.

The gate caught it on its first run, which is the argument for computing
a table rather than typing one: the second version is generated by the
same expression the gate uses to check it. **That is one witness twice
and would be a bad way to establish the numbers are RIGHT** -- what
makes it acceptable is that the table's job is to detect change, not to
certify a value, and the values it holds are stated as measured rather
than as good.


## 16.32 The curve carries its own ground

The temperature curve is drawn twice: the plot's own ground first,
reaching two pixels past the ink on either side, then Weather
Underground's red over it. What it is read against is now a colour this
program chose, whatever the weather shades underneath -- so it leaves
the measured red exactly where it is and stops the washes deciding
whether the forecast is visible.

**The ground is FILLED and the ink is stroked**, which is not how this
started: both were strokes of a wide pen until sec 16.114, and the fills
were rebuilt in device pixels in sec 16.116. The sentence above used to
say "stroked twice ... at 1.5 pixels wider", and both halves had gone
stale -- the mechanism by a change made deliberately, the number by
`halo_grow` being 2.0. Everything below about WHY the ground is there is
unaffected by either.

The same answer this project reached for the tray icon and for the
widget's number, and for the same reason: the ground is not ours to
know, so the ink brings one. It is what map labels do.

**What that did to sec 16.31's table**: the curve's eleven tripwires are
gone -- it does not appear in the wash checks at all now, because
`background` is its ground and PAIRS already checks that.

### 16.32.1 Three things a contrast measurement could not have told me

All three were found by looking at a picture, and the suite was green
for two of them.

**The overlay's halo erased the curve.** The bias-corrected line is
drawn after the temperature curve and runs along it, so its halo laid
ground over the red under every dash -- and the curve then rendered as
DASHED, which in this chart's own language means *arithmetic rather than
measured*. **A legibility fix that makes a measured line claim to be
derived is a worse bug than the one it fixes.** The overlay is not
haloed; its wash contrast stays in the gate as tripwires.

**A ring around every sample dot cut the line.** Same cause -- a halo is
destructive and the dots came after the curve -- and the graph rendered
as a row of dots with black collars. The dots are drawn BEFORE the curve
now. Moving them under costs nothing: where a knot and the curve agree
the line covers the dot, and that is the case where the dot said what
the line already said.

**Then the ring swallowed the dot.** A pen of width w centres its stroke
on the outline, so half falls inside; at the width this needs, a
radius-3 dot became a ground ring with a pinprick of red in it. Two
fills -- a larger disc in the ground, the real one over it -- put the
whole ring outside.

**The shape worth keeping: a halo is not a property of a line, it is an
ordering constraint on the whole drawing.** Every halo must be laid
before every ink, or it reaches back and eats what is already there.
This function does not do that in general; it does it for the three
cases that matter, and the general fix is a restructure recorded rather
than done.

### 16.32.2 The arithmetic that nearly dropped the ring was right and useless

A knot sits on the curve at radius 3.0 and the curve's halo reaches 2.8
from the same centre, so a dot protrudes by two tenths of a pixel and
needs no ring. That reasoning is correct, and I acted on it.

**It is true of the knots ON the curve and false of the ones that
matter.** The line is smoothed, so a knot can sit well away from it --
and those are precisely the samples worth marking, because they are
where the drawn line and the measurement disagree. Two of them landed
straight on the rain wash with nothing under them.

The test caught it only because the fixture was changed to turn sample
marks ON. **The first draft turned them off to keep the measurement
clean, and would have measured the easy half.**

### 16.32.3 A dead colour, found by asking who draws each ink

`stale_warning` is set in both schemes, carried through the contrast
clamp, and asserted about by three tests. **No painter uses it
anywhere.** It was in the palette gate described as "said when a band is
old", which is a claim about a drawing that does not happen.

Found only because the halo forced the question *which inks actually
meet a wash* -- and answering it per ink, rather than per interface,
is what `evidence.md` prescribes for exactly this: a method that exists,
compiles and is obviously correct attracts no suspicion.

It is out of the wash checks and recorded rather than removed: whether
the graph should say staleness in its own colour, or whether the tray
and the status line saying it is enough, is a decision and not a tidy-up.

### 16.32.4 What the test asserts, and the two instruments that failed first

Not "is a halo drawn" -- that is a mechanism, and a test on it passes a
halo one pixel wide, the wrong colour, or on the wrong side. It walks
outward from the ink and asks **which arrives first, a border it can be
read against or the wash.**

Two earlier instruments were wrong, and both failed in the direction
that blames working code:

- **A fixed sampling distance.** The ink is antialiased, so three rows
  below the last pure `#d5202a` are still dark red and read 1.56:1
  against it -- and a sloped column stretches ink and halo differently,
  so the right distance differs per column. The first draft asked for
  four pixels and failed against a halo that was working.
- **Colour identity.** A 1.5-pixel halo under a 2.6-pixel antialiased
  line does not produce a pixel EQUAL to the ground; the tighter side
  reads `#d5202a`, `#33191c`, `#182128`, then wash. Asking for a
  background-coloured pixel failed on eight of seventeen columns while
  the halo was working perfectly.

Walking is immune to both, because it asks the question the drawing
actually has to answer. Sabotaged by removing the halo it reports 34 of
34 sides bare; sabotaged by offsetting the halo two pixels so it covers
one side only, 16 of 17.


## 16.32.5 Verified at one configuration, which is this project's own recurring fault

The halo was written, measured, tested and **committed** against the
desktop layout. The phone draws the same graph with different numbers --
line 2.6 wide against 2.0, sample dots at radius 3.0 against 2.0 -- and
the first run at those numbers failed.

That is sec 16.24.2's lesson arriving again in a different costume. A
proportion taken against the one dimension that had ever varied; a scrim
chosen against the one theme in front of me; a halo sized against the
one layout the suite happened to construct. **The rule that keeps
turning up is not about halos or scrims: a value checked in one
configuration of something that has several has been checked nowhere in
particular.**

The test iterates over both layouts now, which is the cheapest possible
guard and should have been there from the first line.

### 16.32.5.1 What the second configuration found

Three things, none of which the desktop run could have shown:

- **The dot ring was too thin.** A straight edge loses about a pixel to
  antialiasing; a disc loses it on a curve, in two dimensions, at the
  ring's inner AND outer boundary. It has its own constant now.
- **The halo itself was a hair thin.** Its outer blend measured 2.94:1
  against the ink -- and 2.94 against a floor of 3.00 is exactly the
  "rounding difference" this project talked itself into once already
  (sec 16.29.2, where the answer was margin rather than a waiver). 2.0
  rather than 1.5.
- **A flat cap left the end of every run bare.** One side in 1490, at
  the last point of a polyline, where the stroke stops square with the
  ink and the curve's end sits on the wash. **A round cap carries the
  ground half a width past the ink**, which is what an end needs, and it
  is a fix to the drawing rather than a tolerance in the test.

### 16.32.5.2 The instrument was wrong four times, always blaming the drawing

Worth listing, because every one of them looked like a defect in code
that was correct:

    fixed sampling distance   antialiasing and slope defeat it     1.56:1
    colour identity           a thin halo never equals the ground  8/17 bare
    exact-match ink extent    understates a steep run to one pixel  9 bare
    hue-widened ink extent    swallows the halo's own inner blend  32 bare

**Each one produced a specific, plausible, wrong claim about the
picture.** The version that holds asks the question the drawing actually
has to answer -- walking outward and seeing whether a border it can be
read against arrives before the wash -- and treats "still in ink after
four steps" as *this is the line's own direction*, not a failure.

`evidence.md` says when a result surprises you the apparatus is where
the error usually is. Four for four here.


## 16.33 The upper bound, and the question it does not answer

The widget picture is drawn from the LARGER of the two bounds Android
reports rather than the smaller.

**Android reports a RANGE, not a size.** `MIN_WIDTH` and `MAX_WIDTH` are
the lower and upper bounds on the current width, because a widget is one
shape in portrait and another in landscape and the host describes both
at once. Reading the lower bound can draw a picture SMALLER than the box
it goes in, and the `ImageView` then scales it up -- blurring the text
that sec 16.22 exists to keep sharp. The upper bound cannot be too
small, so the picture is never magnified.

**"So it always fills" is the half this does not deliver, and saying so
is the point.** The layout is `fitCenter`, which preserves the aspect
ratio, so a picture whose shape differs from the box's is letterboxed.
The alternatives were considered and both are worse for a graph:
`centerCrop` fills by cutting the axis labels off the edges, and
`fitXY` fills by stretching, which makes a chart misstate its own data.
**A graph can have "no crop and no distortion" or "always exactly
fills", not both** -- unless the picture matches the box, which is what
happens whenever a host reports a single size.

The residual letterbox is bounded by the gap between the two bounds, and
is nothing at all where they are equal.

### 16.33.1 Provably a no-op here, and that is the honest claim

Measured before changing anything: this launcher reports min and max
EQUAL at 337 by 208 dp for the placed widget, and **keeps them equal
through a forced rotation** -- the cover screen's home is pinned to
portrait, so there is no second shape to describe. The rendered picture
is 885 by 546 before and after, which is 337 by 208 at this screen's
2.625 pixels per dp.

So the change cannot be shown to do anything on the only host available.
It is made for the hosts that do report a range, and those are hosts
this workspace has not got.

**That is a weaker position than it looks, and the neighbouring rule is
why.** `harmonization.md` refused to ship a parser for a colour-scheme
file nobody here can open, on the grounds that a plausible format is not
a measured one. The same argument nearly refuses this. What separates
them is that the format there was GUESSED and the bounds here are
DOCUMENTED and already being read -- the change is which of two values
already in hand gets used, and the direction is decided by which failure
is possible: too small magnifies, too large shrinks, and only one of
those loses information.

~~**What was NOT built for the same reason.** The exact box is
derivable -- portrait is `MIN_WIDTH` by `MAX_HEIGHT`, landscape is
`MAX_WIDTH` by `MIN_HEIGHT` -- and that would fill precisely with no
letterbox at all.~~ **Built on the holder's instruction, with the
limitation marked; see sec 16.34.** The reasoning against it stands and
is now a comment block in the code rather than a decision not to write
it.

### 16.33.2 An assumption corrected on the way

Every earlier note in sec 16.22 and sec 16.23 worked from a device
ratio of 3.0. It is **2.625**: 337 dp times 2.625 is 885, which is the
picture's real width to the pixel. Nothing depended on the number --
the render asks Qt for the ratio rather than assuming one -- but the
arithmetic in those entries was checked against a figure that was
wrong, and agreed anyway because both sides of the check used it.


## 16.34 The exact box, added on instruction with its limits in the file

`forOrientation` picks the bound belonging to the orientation the
process is in -- portrait takes `MIN_WIDTH` and `MAX_HEIGHT`, landscape
the other pair -- so the picture is the box exactly, with no letterbox
and no magnification.

Asked for after sec 16.33 argued against it. The argument was not
withdrawn; it is a marked block in `GraphWidget.java`, above the code,
because **the next person to read that function is the one the
limitation is for.**

Three things it says, and they are the whole of what is not known:

- **The mapping is convention, not measurement.** No host here reports a
  range at all, so the branch has never been taken with the two bounds
  differing, on any device this tree has seen.
- **The orientation is this process's, not the host's.** It comes from
  the application's own `Configuration`, and the launcher is a different
  process that can be in a different orientation -- on a foldable with
  the widget on the cover screen and the application open on the inner
  one, they are not even the same display. Where they disagree this
  picks the wrong pair and letterboxes, **which is a failure the version
  it replaced could not have.**
- **Equal bounds make all of it moot**, and that is the case on every
  host this project has met. `forOrientation` returns early on equality,
  so neither the orientation lookup nor the branch runs.

The fallback is the previous behaviour, the larger of the two, chosen on
the asymmetry that decides everything here: **too small magnifies and
loses the sharpness sec 16.22 was about, while too large only shrinks.**

### 16.34.1 The evidence it changes nothing here, and one test that proves nothing

    the device reports min == max            measured twice, and through
                                             a forced rotation
    forOrientation returns before the branch  on equality
    the rendered picture                      885 by 546, unchanged

**Comparing the two renders pixel by pixel was tried and is worthless.**
290,581 of 483,210 pixels differ -- and that is expected, because the
view follows `now`, so the time axis, the curve and the temperature all
move between two renders taken minutes apart. A test that reports a
large difference for a change that provably did nothing is not a weak
test, it is a test of the wrong quantity, and quoting its number either
way would have been noise dressed as measurement.


## 16.35 A screenshot found the widget quoting a moment nobody asked about

The widget picture had the cursor readout in it -- a box across the top
saying *19:00 18.0 C 0.0 mm/h 1% ... nowcast*, lying over the current
temperature and the day label.

**The readout follows a cursor, and on a phone a drag leaves it parked
where the finger stopped.** That is deliberate and right in the window:
a touch has no hover, so parking the readout is the only way a finger
can read a value at all. The widget inherited it, and there it is a
stale sentence about whatever moment somebody last happened to touch,
competing with the number the widget exists to show.

Cleared for the render and put straight back, like the ground and the
contrast clamp beside it.

**Found by looking, not by measuring.** Every gate was green, the
palette gate had nothing to say about a box that is legible and
correctly drawn, and no contrast measurement can express "this is the
right answer to a question nobody asked". It took a screenshot on the
device, and it only appeared at all because a session had dragged the
graph an hour earlier.

### 16.35.1 The borrow is a destructor now, and the first test of it was vacuous

`bbq_write_widget_picture` changes four things about the graph -- size,
ground, contrast clamp, parked readout -- on the LIVE graph the user is
looking at, every five minutes. `bbq_borrowed_graph` saves them in its
constructor and restores them in its destructor, so a `return` added
later cannot leave the window resized, unclamped, or missing the answer
to a question somebody had just asked.

**The first version of the test called `bbq_write_widget_picture`
directly, and off Android that function returns immediately.** It
asserted that a no-op changes nothing, and passed for exactly that
reason -- the vacuous pass, written by somebody who had just spent a day
writing about vacuous passes. Making the borrow its own type, compiled
on every platform, is what turned the test into a test.

It now changes all four inside the scope and **asserts they really
changed** before asserting they came back, because a restore test whose
setup silently did nothing is the same failure one layer along.

### 16.35.2 What is verified and what is not

    the restore          tested everywhere; sabotaged by dropping the
                         cursor line, and it fails naming 37 and -1
    the clearing         Android-only code, so no test here can reach
                         it. Verified on the device instead, with a
                         positive control -- see below.

~~The device would not hold still for it.~~ **Done once the phone was
held awake**, and the shape of the check is the part worth keeping.

**An absence proves nothing without a control**, so the run establishes
both halves at one moment: drag the graph to park a readout, screenshot
the WINDOW to show it is there, and read the picture the same render
wrote.

    the window   22:15 13.0 C 0.0 mm/h 1% 8 km/h nowcast   parked
    the picture  no box; the current temperature clear      absent

Without the first line the second says only that no readout happened to
be parked, which is the state the widget was in for most of this
project and is exactly why the defect survived so long.

Worth knowing for the next device session: Samsung's Freecess freezes
the application whenever the screen dozes -- `FZ : se.vibes.bbq_predictor
... reason: LEV` in logcat -- so a dozing phone renders nothing and the
picture never appears. `svc power stayon usb` did not hold the cover
screen; `input keyevent KEYCODE_WAKEUP` did, where `KEYCODE_POWER`
toggles and turned it off again as often as on.


## 16.36 The same fault one field along, and worse

The lens from sec 16.35 was: **what else does the widget render inherit
from the live window that belongs to the user's session rather than to
the weather?** The readout was one. The VIEW is another, and it is
worse.

The render set four things -- size, ground, clamp, cursor -- and never
touched the view. The view belongs to whoever last dragged the graph.
So a window left panned at last Tuesday put **last Tuesday on the home
screen**, under a current temperature drawn from the composite at now,
beside a now-marker that had gone off the edge. Every element of that
picture is individually correct and the picture is a lie.

`bbq_pose_graph_for_picture` calls `follow_now()`, and the user's view
is put back the moment the render is done.

### 16.36.1 The fix was briefly worse than the defect

`follow_now()` went into the pose while `bbq_borrowed_graph` still
restored four things. **A render every five minutes would have snapped a
panned window back to the present under the reader's hand** -- and
unlike the defect it was fixing, that one moves the thing somebody is
currently looking at.

Caught by writing the restore test before believing the fix, which is
the only reason it never ran that way. The borrow takes five things now.

**And "following" is not a view, so it cannot be restored as one.**
`set_view()` pins a range and stops the graph tracking the clock, so
restoring a following window that way would freeze it at whatever second
the render happened -- a graph that has quietly stopped moving, which
shows up minutes later as a bug about something else entirely. The two
cases are separate branches with a test each, and each test fails when
the other branch is used for both.

### 16.36.2 Extracting the pose is what made any of it testable

The render is Android-only, so until now the pose could be checked by
screenshot and by nothing else -- which is exactly the limitation
sec 16.35.2 had to record as outstanding, and exactly why a defect in
the same function survived beside it.

`bbq_pose_graph_for_picture` compiles everywhere. All five differences
between what a window is for and what a widget is for are now asserted
in the suite, and each one fails when removed:

    the view      "the picture would show whatever range the window
                   was left panned to"
    the readout    Actual 37, Expected -1
    the restore    both directions, one test each

**The Android-only part is now the JNI and the file write, which is
where it should have been.** A platform guard is a reason a thing cannot
be tested; it is not a reason for logic to live inside it.

### 16.36.3 Verified on the device, both halves at one moment

~~The device demonstration was attempted and abandoned.~~ **Done.** The
run panned the window three days back, deleted the picture, and waited
for the next fetch to render one:

    the window, after the render    Thu 08:00 .. Thu 14:00, and the
                                    readout still parked at 14:54
    the picture from that render    Sun 20:00 .. Mon 02:00, the window
                                    around a 17:58 clock

**Both halves matter and only together.** The picture following now is
the fix; the window still sitting at Thursday is the proof that the fix
does not drag a reader back to the present, which is the failure
sec 16.36.1 describes and which no amount of looking at the widget alone
would have shown.

**And it settled a suspicion that was heading somewhere wrong.** Three
earlier attempts saw no render for four hundred seconds and I began to
wonder whether periodic refreshes produced widget pictures at all --
every successful render in the session having followed a restart. They
do: this one arrived after 240 seconds, which is the `current` band's
five-minute cadence. The earlier silence was Samsung's Freecess freezing
the process whenever its window is not visible, which the logcat line
had said the first time.

**A dark screen is not a quiet program.** On this device an app with no
visible surface does not fetch, does not emit, and does not render -- so
every measurement taken through it measures the lock screen.


## 16.37 A clean-tree check, and the leak it found in the packaging

Everything this session touched had only ever been built incrementally,
so the tree was wiped and rebuilt three ways:

    make test, serial, from clean        12 binary(ies), 0 failed
    make -j12 tests-build, from clean    rc=0, 12 of 12 linked
    make deb                             rc=0, suite ran, lintian clean
                                         but for initial-upload-closes-no-bugs

The parallel run matters because `check: style test` exists and
`debian/rules` has no `dh_auto_test` override, so **the package build
runs the whole suite in parallel** -- the configuration sec 15.9.1's
object-name race actually broke. The per-target object directories still
hold.

**The leak: `make deb` was dropping a debug package outside the
project.** The rule moved `bbq-predictor-dbgsym_...ddeb`; dpkg writes
`...deb`. So every package build since left one in the parent directory,
silently and for ever, which is the same defect `build-and-commit.md`
records raidcfgd finding in its own first attempt.

The rule reads the `.changes` manifest now rather than spelling names.
dpkg chooses those names and has already changed one of them, so a list
written here is a copy that can go stale; a manifest cannot. And it
FAILS in two directions rather than shrugging -- if a file the manifest
names is missing, and if anything matching the package name is still in
the parent afterwards. **A collector is proved by what it leaves
behind**, and the old one reported success while leaking.

### 16.37.1 The failure that started it was mine, and so were three others

The first clean run reported `test_view` failing to link with undefined
moc symbols, which reads exactly like sec 15.9.1 returning. It was not.
A background task had been killed mid-build and the next run continued
on that tree, where an object left half-written is newer than its source
-- `make` trusts it and the linker does not.

sec 15.9.1 records the same interruption producing a false PASS: *five
of twelve with no failure is not a pass, it is an unfinished measurement
that reads exactly like one.* Mine produced a false FAILURE. **Either
way the number described the interruption rather than the software**,
and the sign it comes out with is luck.

Three more, all this project's own rules and all in one stretch:

- `make test 2>&1 | tail -25` threw the build log away before anything
  had passed, so the diagnosis had to start over from clean.
- The task then reported **exit code 0** for a failed build, because a
  pipeline's status is its last process's.
- Two steps were spent theorising about moc rules that were never wrong,
  from the 27 lines the `tail` had left.

**The apparatus was wrong four times and the code was wrong once**,
which is the ratio `evidence.md` predicts and the reason its advice is
to suspect the instrument first.


## 16.38 A server address, marked as connecting to nothing

**Wired since sec 16.38.3** (2026-11-02): the list is the route list
the client tries, and its default is this machine's daemon and then
vibes.se's routes. What follows is the placeholder as it stood.

Asked whether the server could be default-hardcoded to `vibes.se` so
clients find it. Added on instruction as a placeholder, with the
limitation in the code rather than only here:

    bbq_settings::server_hosts()  ->  localhost:7373, vibes.se:7373

**Nothing connects to these.** `grep` for `QTcpServer`, `QHttpServer`,
`listen(` and `bind(` across `src/` finds nothing, and sec 15.5's first
open question is that the internal series has no wire form at all. So
the default is an address for a port nobody serves, speaking a protocol
nobody has written down, and it says so at the declaration.

**The port is a placeholder inside a placeholder.** 7373 was checked
against `/etc/services` and is unassigned there, which is the whole of
its claim. Which port to use belongs to sec 15.5's format question.

### 16.38.1 The order is the part that is a decision

Local first, and not for tidiness. A machine running the packaged timer
already has the archive on disk (sec 15), so asking a remote for what is
under your own hand is slower, needs a network, and **tells a third
party which stations you watch.** The remote is a fallback and never a
first choice.

That is what the test asserts, and it asserts it by POSITION rather than
by value: pinning the literal list would fail the day somebody adds a
second local candidate, which is a change the test should welcome.
Reordered so the remote comes first, it fails naming the host.

**And the default remote is one person's machine.** Shipping it in a
package points every installation at that host and tells it what each
reader is watching. That is a hosting and a privacy commitment rather
than a convenience default; it is the holder's to make, and it is
written at the declaration so whoever wires this up meets the sentence
before the address.

### 16.38.2 A sabotage that passed, and the comment it corrected

`set_server_hosts` removes the key for an empty list, and the comment
said that was what stopped a caller ending up with no candidates.
Deleting the branch to watch the test fail, **the test passed.**

It is not what stops that: `server_hosts()` returns the default whenever
what it reads is empty, so the writer's branch changes no behaviour at
all. The comment was describing a guarantee that lives one function
away.

The branch is kept -- a dead key in a file people are meant to open is
worth not writing -- and both the comment and the test's now say which
half actually holds the property. **A sabotage that passes is not a
wasted experiment; it is the one that finds a claim nothing was
checking.**

### 16.38.3 The list became the routes, so a publisher of one's own is reachable

`server/public_key` was documented "for somebody running their own
publisher", and the routes were fixed to vibes.se. Such a person could
set their key, and the applet still asked vibes.se. vibes.se's files do
not verify against another key, so the server path failed every round
and the applet went back to scraping. The key alone did nothing. The
host list of sec 16.38 was the missing half, and nothing read it.

`bbq_server_routes_from` reads the list:
- `host` or `host:port` is a daemon, on 7227 when no port is given;
- `[::1]:7300` is an IPv6 literal;
- `https://host/path` is a static tree, with a slash added, since
  `resolved()` would otherwise fetch beside the tree;
- any other scheme, a port out of range or an empty name is skipped;
- a list with nothing usable gives the default, as an unset one does,
  so a typo cannot turn the server off.

The window and the background fetch both pass it to the feed.

**The default keeps both recorded decisions.** It starts with
`localhost:7227`, which is sec 16.38.1's local first. Then come
vibes.se's daemon on 7227 and on 443 and its static tree, which is sec
15.12's vibes.se first. The default strings live once, in
`bbq_server_default_hosts`. Settings and the transport both read them,
so there is no second copy to drift. Port 7373 is gone with the
placeholder: the daemon listens on 7227 (`bbq-predictor-serve(8)`).
Where nothing listens locally, the connection is refused at once and the
next route is tried; the client already keeps whichever route answered.

**Measured:** `test_server_client` pins each spelling, the skips, the
fallback and the default's order, and fetches a head through a listed
`127.0.0.1` route after a refused one. Two sabotages were each caught.
Dropping the slash failed the parsing test with `.../tree` against
`.../tree/`. Putting vibes.se ahead of localhost failed the new order
test, and also `test_window`'s position test from sec 16.38.1 ("the
first candidate is vibes.se:7227"). The README's configuration section
shows both keys. QSettings was checked to read the comma-separated
value back as two entries.

**Not covered by a test:** the two call sites that pass the setting to
the feed. Each is one line, beside the key it has always passed.


## 16.39 The daemon's exit code, and the band it never asked for

sec 18's first item, reported in 2026-09-03 and recorded rather than
fixed. It is the exit status the packaged systemd timer reads, so it
was worth fixing rather than knowing about.

`failures` is incremented in exactly one place -- the `band_failed`
handler -- so it counts bands that were requested and refused. **A band
never REQUESTED neither fails nor arrives**, leaving the count at zero
and `timed_out` false, and the run printed *every band answered* and
returned 0 having asked for two of six.

**The hole is exactly one condition wide**, which is what makes the fix
small rather than a survey. `bbq_wu_feed::refresh` starts the forecast
bands only under `if (m_have_geocode)`, and a band that WAS asked and
neither answered nor failed would have held the event loop open until
the timeout. So "everything was asked" is "there was a geocode to ask
with", and nothing else; `feed.has_geocode()` already existed.

It is not the ordinary path. The geocode is normally back-filled from
the observed reply, and this is the case where an HTTP 200 carried an
empty observations array -- which raises no error anywhere and left four
bands unrequested in silence.

`bbq_fetch_verdict` is a header of its own because `fetch_once.cpp` has
a `main()` and cannot be linked into the suite. The decision is the part
worth testing, and putting it where a test can reach it is the same move
that made the widget's pose testable in sec 16.36.2. The whole truth
table is asserted rather than the one broken cell, because a fix aimed
at one cell is how the other three quietly change.

### 16.39.1 The sabotage passed, and the build was why

Reverting the rule to watch the test fail, **the test passed.**

`src/wu/fetch_verdict.h` was named in no `.pro` or `.pri`. qmake tracks
a header only if something names it, so it appeared nowhere in the
generated Makefile, `touch` on it rebuilt nothing, and the test had been
asserting against an object built before the sabotage existed.

That is `build-and-commit.md`'s own rule -- *never conclude that a test
passes or fails from a binary the build step did not rebuild* -- met in
code twenty minutes old, by the person who had been quoting it all day.
Named in both project files, the same sabotage fails:

    Actual   (bbq_fetch_verdict(0, false, false, true)): 0
    Expected (bbq_fetch_outcome::partial)              : 1

**Swept afterwards: 27 headers under `src/`, and that was the only one
untracked.** So this was not a standing rot; it was a new file arriving
without the one line that makes it real. Which is exactly the kind of
gap that recurs, because reading the `.pro` is not part of adding a
header.

`tool/build_wiring.py` is in `make style` now (it was
`header_deps.py` for an hour; sec 16.40 says why it grew a name). It carries its control
inside it -- a synthetic pair where one header is missing and one is not
-- and refuses to report at all if the comparison cannot separate them,
or if either the header list or the named list comes back empty. Two
controls beyond that: unnaming `fetch_verdict.h` again, and an
untouched new header nobody has listed. Both fire.

**The general shape is worth more than the gate.** A test binary that
did not rebuild is the vacuous pass in its most expensive form, because
every other signal -- the suite, the gates, the exit code -- says the
same thing it says on a real pass. The only thing that separates them is
making the code wrong on purpose and watching, and that only works if
the build agrees to notice.


## 16.40 The same silence one directory along

`header_deps.py` became `tool/build_wiring.py` and grew a second check,
because the fault it was written for has a sibling with the identical
shape: **a file exists, nothing names it, and the build reports success
while doing less than it appears to.**

    a header not named in a .pro   editing it rebuilds nothing, so a
                                   test asserting on it can never fail
    a test .pro not in tests.pro   the binary is never built and never
                                   run, and `make test` reports the
                                   others passing

The first cost a passing sabotage (sec 16.39.1). The second has not
happened here -- all twelve projects are registered -- and is gated
anyway, because reading `tests.pro` is not part of adding a test, which
is exactly why the first one happened.

**Renamed rather than extended under the old name.** `evidence.md` says
a detector has to be renamed before it is trusted, because its name is
what the next person points it at, and `header_deps` pointed at half of
what the file now does.

### 16.40.1 The second control found the gate reading text rather than meaning

The first control -- an unregistered `test_scratch.pro` -- fired at
once. The second, commenting out every registration in `tests.pro`,
**passed.**

The pattern matched `test_feed.pro` anywhere in the file, including on
lines beginning with `#`. So a `tests.pro` with every entry commented
out, which builds nothing at all, would have been reported as twelve
projects registered -- the gate agreeing with a suite that had stopped
existing.

Comments are cut before matching now, and the same control reports that
the list is empty and refuses to give a verdict:

    build-wiring: tests.pro names no test project, so the pattern has
    stopped matching

**Two controls were needed because they fail differently.** The first
asks whether the gate can see a file that should be listed; the second
asks whether it can see a listing that has stopped being real. A gate
checked only by adding a file would have shipped believing a commented
build was a working one.


## 16.41 Every gate that reads source counted comments as code

The lens from sec 16.40.1 -- a gate fooled by a commented-out line --
pointed at the other gates, and **all four that grep source had the same
fault.** Measured by commenting out the thing each one exists to find
and watching it report success:

    signal_listeners   both connects for a signal    "0 unheard"
    palette_contrast   a colour assignment           palette clean
    exit_codes         a `return 3;`                 3 still returned
    man_options        every parse site for --station  22 options

Four gates, one fault, and in each the gate went on describing a program
that had stopped containing what it described.

**The signal gate is the one that shows the shape**, because it had the
answer already: its declaration half skipped comment lines and its
search half read the whole file. *The two halves of one gate disagreed
about whether a comment is code, and the half that mattered said no.*

`tool/cxx_text.py` strips them, shared rather than copied four times --
four copies of a rule is four things to be wrong, which is the argument
this project already makes about a number written in two places. Each
gate calls its `self_check` first and refuses to report if the stripping
is broken, because a silently-unstripped helper restores the original
fault in every caller at once.

The `//` inside a string literal is truncated by this, which can only
make something LOOK absent and never make an absent thing look present.
That is the safe direction: a false finding prints a line to go and
read, a false silence prints nothing.

### 16.41.1 A control that does not fire is not a pass

The man gate went on passing after its control, and the gate was right:
`--station` is parsed at two sites in `main.cpp` and only one had been
commented. **The control had not removed the option, so it was not
asking the question it appeared to ask** -- the same mistake as
`grep -c` returning 0 for a `sed` that matched nothing, and reading the
zero as a result.

Both sites commented, it fails as it should:

    man-options: --station is documented but not accepted

The signal gate's control was right the first time only because that
signal's two listeners were both obvious. **A control has to remove
every instance of what it removes**, and how many there are is a fact
about the tree rather than about the gate.


## 16.42 "+N more" now says what it is about

The verdict named the best grilling window and counted the rest:

    Best window: Sun 16:00 to 20:30  (4.5 h, score 0.67)   +2 more

**And there was no way to see the rest.** The plot shades every window,
so they were reachable by panning until a band happened into view --
which is not an answer, it is a place to start looking. A count with
nothing behind it is worse than no count: it tells a reader there is
more and does not say where.

The tooltip lists them all, including the best, so it is a list rather
than a remainder -- somebody comparing them should not have to hold the
label in their head to know what the others are being compared against.

A tooltip rather than a row of its own because these are the ANSWERS TO
A QUESTION SOMEBODY ASKED rather than something the glance needs.
Sec 3.19.2's rule about the graph applies to the furniture around it: a
second sentence competing for the same attention makes the first one
worse.

The list is built by `bbq_grill_window_list`, a free function, because
the label is filled from a private refresh that runs on a feed signal --
a string built inline there is a string nothing can assert on.

### 16.42.1 The builder was tested and nothing called it

The first test asserted the RELATIONSHIP rather than the text: the label
promises `size - 1` more, so the tooltip must carry `size` lines.
Sabotaged to list only the extras, it fails.

**Sabotaged by deleting the `setToolTip` call entirely, it passed.**

That is this project's own rule -- *a correct function is not a working
feature* -- met by a test written an hour after quoting it. The builder
was proved and the wiring was not, which is the half that decides
whether anybody ever sees the list.

`refreshing_the_status_actually_hands_the_label_that_list` drives the
private refresh and compares the label's tooltip against what the
builder produces -- against the BUILDER rather than a literal, so a
wording change does not break it and a disconnection does. It fails on
the deletion the other test slept through.

`test_window` is a friend of `bbq_wu_feed` now, which is what lets it
put a composite where the refresh reads one. That suite exists to check
wiring (sec 14.10), and the wiring here reads that composite.

### 16.42.2 The fixture described weather the code never looks at

The wiring test failed on correct code first. `refresh_status` searches
`now .. now + 3 days`, and the fixture was pinned at epoch 1700000000 --
November 2023 -- so the search found nothing, the label took its "no
grilling window" branch, and the tooltip was legitimately empty.

**A fixture in the wrong range and a defect are the same red**, and the
difference is which one you go looking for. It is built from
`currentSecsSinceEpoch()` now, and says why in a comment, because the
next person to copy this fixture will copy the epoch with it.


## 16.43 A number the scorer computed and nobody read

`bbq_window::worst` -- the lowest score anywhere in a grilling window --
was computed at two sites in `grill.cpp`, stored on every window, and
**read by nothing in the tree.** Found by asking the question the dead
palette colour taught (sec 16.32.3): which computed values have no
consumer.

It is worth saying rather than deleting, and that is the whole
judgement. **Two windows with one mean are not one afternoon**: 0.70
steady and 0.70 with a shower through the middle are different plans,
and the mean cannot tell them apart. The tooltip added in sec 16.42 is
exactly the surface for it -- the detail somebody asked for rather than
the glance.

    Sun 16:00 to 20:30  (4.5 h, score 0.67, dips to 0.31)

**Shown only when it prints differently from the mean**, which needs no
threshold anybody has to justify. A line reading *score 0.70, dips to
0.70* says nothing twice, and any numeric threshold would be a constant
somebody would later have to defend. The rule is "it reads as a
different number", and the test pins the case that would break if the
rule were swapped for a tolerance: a worst of 0.7004 against a mean of
0.70 must stay silent.

Sabotaged both ways -- never printed, and always printed -- and it fails
in both. A condition like this has two failure directions and a test
that checks one of them is half a test.

### 16.43.1 The lens, and a thing it correctly declined to find

The same sweep looked at the verdict's other paths for state set on some
branches and left stale on others. It found one candidate and **rejected
it**: `bbq_locator::unavailable` writes the failure reason into the Find
button's tooltip and `located` never clears it.

That cannot happen. `locate_once` is called exactly once, at
construction, and the locator latches to a single answer per request --
so the two handlers are mutually exclusive within a run. **A defect that
cannot occur is not a defect**, and fixing it would have added a line
whose reason was never true. Recorded because the next reader will see
the same asymmetry and reach for the same fix.


## 16.44 A tooltip is not an answer on a touch screen

Sec 16.42 put the other grilling windows in the verdict's tooltip and
called the promise kept. **On the phone it is not reachable at all.**

Measured on the device rather than reasoned about: a 2.6-second hold on
the label changed **not one pixel** outside the clock. A tooltip needs a
pointer that can rest somewhere without pressing, and a touch screen has
no such gesture -- so the list was available on a desktop and nowhere
else, which is not where this program mostly runs.

This is `working-practice.md`'s own case arriving here: *an override
that only one input device can produce is not an override on the
other*. The terminal's escape was Shift, which a phone has not got;
this one's was hover.

`bbq_metrics::detail_must_be_visible` says it, so the layout carries the
fact rather than the verdict guessing at it. Where it is set, the extra
windows go on the surface:

    Best window: Tue 16:00 to 18:00  (2.0 h, score 0.54)   +1 more
    Mon 18:00 to 20:00  (2.0 h, score 0.52)

**The extras only, not the whole list.** The tooltip carries every
window because it covers the label it belongs to; inline, the summary is
the line above and repeating it would name the best window twice.

Asserted as the DIFFERENCE between the two layouts rather than the text
of either: the phone must show more than the desktop, whatever either
happens to say. The test refuses to run at all if the fixture scored one
window, because then both strings are the summary and the comparison
would agree however this was wired.

### 16.44.1 Placed beside the count, after being placed anywhere

The first version appended the list at the end of the verdict, and on
the device it came out **under the record line** -- a sentence about
forecast accuracy sitting between "+1 more" and the one more. Correct
and unreadable.

It is written where the count is made now.

### 16.44.3 And the fix put the record note in the wrong place

The reorder was right and made a second fault visible in the same
screenshot. `verification_note` opens with three spaces and no break,
and had always relied on the label's word wrap to fall onto its own
line -- which it did while the summary filled the line above it. With
the extras inserted, the last of them ends mid-line and the note ran
straight on from it:

    Mon 18:00 to 20:00  (2.0 h, score 0.52)   record: hourly @2d  bias

One sentence made of two, and a reader has no way to know where the
window stops and the accuracy note starts.

A hard break where the extras are, rather than trusting the wrap again:
what a wrap does depends on the width, the text and the font, none of
which this code can see and all of which the next change will alter.
**It had been correct by coincidence for as long as the line above it
happened to be full.**

Three device screenshots for one feature -- the tooltip that could not
be opened, the list under the record line, and the note glued to the
list -- and every one of the three was invisible to the suite, which
stayed green throughout. There is no assertion for *reads as two
sentences*.

### 16.44.2 An assertion that passed for a reason the program does not have

The test compared `phone.startsWith(desktop)`. That was true while the
extras were appended at the end; once they moved beside the count it was
false in general -- and the test went on passing, **because this fixture
stores no verification, so the note that would follow them is empty.**

A true assertion about a case the running program does not have. It
compares the first line of each now, which is what actually holds.

**Reordering code invalidates assertions about its output, and nothing
says so**: the test kept passing, the sabotages kept failing, and only
reading the assertion against the new shape found it.


## 16.45 A number that was correct and unreadable

Read off the phone:

    last error: observed: ISTOCK877 has not reported for 1248 minutes

Twenty-one hours, said in a unit nobody converts in their head. The
number was right, the unit was fixed, and the message stopped being
legible the moment the span outgrew it.

`bbq_describe_duration` says it in units a reader thinks in, and the
thresholds are **the ones `GraphWidget.describe` already uses** for the
widget's own staleness line -- minutes under an hour, hours under two
days, days beyond. That file is Java and cannot share the function, so
the agreement is stated in a comment rather than assumed: two surfaces
of one program should not disagree about how long a while is.

The second message went with it. It said "%3 hours before the day did",
which has the same fault pointed the other way: a hole of forty minutes
read as "0 hours".

**The minutes stay while the hours are few**, because *3 h 5 min* is a
different afternoon from *3 h 55 min* and both round to three. Past two
days they are noise.

A negative span answers "no time at all" rather than "-3 min". A clock
that has moved is not a duration, and the vaguer true answer beats the
precise nonsense inside a sentence about how long something has been
quiet.

### 16.45.1 Boundaries, not samples

The test asserts each unit switch from both sides -- 59 min and 1 h 0
min, 47 h 59 min and 2 days -- rather than a few values from the middle
of each range. **A unit switch is exactly where an off-by-one lives, and
the middle of a range is where it cannot be seen.** Sabotaged never to
leave minutes, and to reach days a day early, it fails at the boundary
in both.

~~**Not yet seen on the device.**~~ **Seen**, and not on the device --
`--shot` renders the same window from the same C++ (sec 16.47):

    last error: observed: ISTOCK877 has not reported for 22 h 25 min


## 16.46 The same fault at the other end of a range

The lens from sec 16.45 -- a number correct in a unit chosen once and
wrong at the other end of its range -- pointed at the station list,
which printed one decimal of kilometres:

    ISTOCK877  0.0 km

**That is not a corner case.** With no location fix the geocode is
back-filled from the watched station's own position, so discovery asks
about a point that station sits on and returns it at zero. The list then
reports the neighbour it knows best as though its distance were missing.
340 m read as "0.3 km" for the same reason.

Metres under a kilometre, rounded to ten of them -- the provider's
figure is its own arithmetic over coordinates it rounded first, and a
metre of precision here would be invented. Sabotaged to round to the
metre, the test fails on `0.3449 km` reading as `345 m`.

`duration.{h,cpp}` became `units.{h,cpp}` and holds both. Named for what
it holds rather than for the first thing that went in it, which is the
argument sec 16.40 makes about renaming a detector before trusting it.

### 16.46.1 What was deliberately left alone

`main.cpp` prints the same distance in a station TABLE, right-justified
into six columns. It keeps kilometres: a column of mixed units cannot be
scanned down, and the fixed unit that is wrong in a sentence is right in
a table where every row shares it.

So the two do differ, and that is the decision rather than an oversight.
**A shared formatter is worth having and is not worth forcing where its
answer is the wrong shape.**


## 16.47 The project had a tool for this and I spent the day on a phone

`--shot FILE --layout mobile` fetches, renders the window to a PNG and
exits. Its own help says why it exists: *looking at the picture is how
layout defects actually get found.*

Three claims recorded as unverified in the last few sections were
settled by two runs of it, with the phone unplugged:

    the duration line     "has not reported for 22 h 25 min"
    the verdict block     extras beside the count, record on its own
                          line, "dips to 0.51" present
    the distance          "ISTOCK877  50 m", where the station table
                          says 0.1 km for the same station

Both figures are right at their own precision, and the second is the
more useful -- which is the whole of sec 16.46 demonstrated on real
data rather than on a fixture.

**The distance needed setting up, and that is worth knowing.** A bare
`--shot` shows the station with no distance at all, because nothing has
discovered any: `--discover --geocode LAT,LON` fills the store first,
and only then does the box have something to format. A shot taken
without that step would have shown a clean-looking window that never
exercised the change.

### 16.47.1 What a shot can and cannot answer

**It renders the same C++**, so anything about text, wrapping, ordering,
colour or layout is as true in the PNG as on the glass. Every fault in
sec 16.42 to sec 16.46 would have been visible in it.

**It is not the platform.** The tooltip in sec 16.44 could not have been
tested this way at any resolution: what was wrong there was that a touch
screen has no hover, and a desktop render has a mouse whatever layout it
is asked for. The same goes for the widget, Freecess, the fold state and
the device pixel ratio.

So the division is not desktop-versus-phone, it is **drawing versus
platform** -- and the drawing half is a second away on this machine
while the platform half needs a phone that is awake, unlocked,
enumerated and unfrozen. Reaching for the phone first cost several
rounds of exactly the wrong tool this session.


## 16.48 The station this program watches, with its name cut off

First use of `--shot` on a layout nobody had looked at today, and the
desktop row read:

    Station: [ :K877  50 m ]

The station being watched, with the part that names it clipped away. Two
minutes after sec 16.47 said the tool finds layout defects, it found
one.

**The cause is not the width.** `setMinimumWidth(90)` is deliberate --
sec 10.6.1 lowered it because a desktop-sized floor became a lower bound
on the whole window and clipped everything to its right on a phone.
Raising it would break that again.

A combo's default policy is `AdjustToContentsOnFirstShow`, and **this
box is empty at first show**: the stations arrive from discovery,
seconds or a fetch later. So its width was decided against a placeholder
and never revisited. `AdjustToContents` makes it ask again when the list
arrives; the floor and the 230 ceiling are untouched, so neither the
phone's lower bound nor the guard against one long name widening the row
changes.

### 16.48.1 The test has to show the window

The failure keys on the first show having happened while the box was
empty, which is the running program's order and not a test's default. A
test that never shows the widget passes with the policy reverted --
there has been no first show to freeze anything.

Shown, and sabotaged back to the default, it says exactly what went
wrong:

    the box asked for 72 px empty and still asks for 72 with a
    station in it

**72 pixels is the whole defect in one number**, and it took showing the
widget to get it. An assertion about a size hint is worth very little
until the lifecycle that computes it has actually run.


## 16.49 The same unit fault, two lines below the one that was fixed

`--fetch-once` prints the archive's holes, and printed them in minutes:

    hole    09-04 02:09Z..09-04 22:05Z  (1196 min)
    holes   2, worst 1196 min

Twenty hours, in the report a person opens **when the archive looks
wrong** -- which is exactly when a number should not need converting.
Two lines above it, the band failure already read *"has not reported for
22 h 12 min"*, because sec 16.45 had fixed that one.

    hole    09-04 02:09Z..09-04 22:05Z  (19 h 56 min)
    holes   2, worst 19 h 56 min

**A fix applied where the fault was noticed is not a fix applied where
it lives.** sec 16.45 changed the two messages that had prompted it and
stopped; the same expression sat in the same file, in the output of the
same command, and was read past. The lens was right and its sweep was
one function wide.

### 16.49.1 Three things that were checked and were fine

Recorded because a sweep with nothing to show is a measurement only if
it says what it looked at.

- **The tray icon at both sizes.** Rendered at 44 and 22 after
  `reading_label` was extracted from it in sec 16.42. The halo holds at
  22 without closing the counters of the 5, which is what the comment
  beside that code worries about.
- **`rc=3` from a live fetch.** Not a regression from sec 16.39's
  verdict change: `observed` genuinely failed, the station having been
  quiet 22 hours, and the composite still covers now. Partial is the
  right answer and the unit forgives it by name.
- **A tray reading of 15 against a report of 15.5.** These came from
  runs minutes apart, so they are not a disagreement and **not an
  agreement either** -- the value moves. Recorded as unresolved rather
  than as a check that passed: the two surfaces cannot be compared
  without one run producing both.

### 16.49.2 And the tool's output was cut by the reader again

The tray shot appeared to write a file it never announced. It announces
both, and `| tail -2` had eaten the first line -- the third time in one
session that reducing output before reading it produced a false finding
about a working program.

It cost nothing this time because the file list was checked before
anything was written down. **That check is the only reason it did not
become a section about a defect that does not exist.**


## 16.50 Sweeping for the expression, not for the next place I looked

sec 16.49 said a fix applied where a fault was noticed is not a fix
applied where it lives. So the tree was swept for the expression rather
than for the next report anybody happened to read:

    grep -rn "/ 60\|/ 3600\|/ 86400" src/ --include=*.cpp

Five sites, one of them a genuine third instance:

- **`tray_icon.cpp`** said *"Oldest band %1 min old"*, so a station quiet
  overnight read as **1332 min old** in the tray's tooltip. Fixed, and
  tested by what it must NOT contain as well as what it must -- a tip
  carrying "22 h" and the raw minutes beside it would satisfy a bare
  `contains`.
- **`history.cpp`** prints hours in a `qWarning` about a quantity that
  never changed. A developer's log line rather than a reader's, and
  hours are the right grain for "across N hours of observations".
  Left.
- **`main_window.cpp`**, twice: a grilling window's length as `%1 h` to
  one decimal. The policy's floor is two hours, so there is no sub-hour
  case to render badly, and "4.0 h" is what somebody planning an
  afternoon wants. Left.
- **`forecast_graph.cpp`**: `((from / 3600) + 1) * 3600` is tick
  alignment, not display. Left.

**Four of five were correct, and the sweep was still worth running** --
because the one that was not had been printed in front of me all
session, in the tray tooltip, and no amount of looking at the window
would have shown it.

### 16.50.1 The shape of the sweep is the finding

Each of the three real instances was found a different way: the status
line by reading the phone's screen, the hole report by running the CLI,
and this one by grepping for the arithmetic. **The first two are
sightings and only the third is a search**, and the third is the only
one that can say the tree has been swept.

The two that were left are recorded with their reasons, because the next
person to run that grep will find the same five lines and should not
have to re-derive why two of them are fine.


## 16.51 Searching for dead fields, and the two ways the search lied

`stale_warning` (sec 16.32.3) and `bbq_window::worst` (sec 16.43) were
both found by chance -- a colour nothing painted, a number nothing read.
Two sightings of one class, so it was worth a search: every field of the
model structs, against every member access in `src/`.

**43 fields across 7 structs, 0 with no reader.** So the class is closed
for the model, and the next instance will have to come from somewhere
else.

That result is only worth writing down because the search was made to
fail first, and it took two goes.

### 16.51.1 A false positive: a member read by its own class

The first run reported `bbq_reliability_bin::probability_bin` dead. It
is not -- `forecast()` reads it, in the struct's own body, as a bare
name with no `.` or `->` in front of it. A pattern looking for member
ACCESS cannot see a member used by the class that owns it.

Checked before it was written up, which is the only reason it did not
become a section about removing a live field.

### 16.51.2 A false negative: the comment that kept a field alive

With that fixed the search still needed a control, so the dip from
sec 16.43 was reverted to make `worst` unread again. **The search
reported nothing.**

`bbq_window` carries the comment *"Mean and worst score across the
window"*, and the detector counted that line as a reader. Comments read
as code -- the exact fault swept out of four gates in sec 16.41, in a
script written hours later by the person who had swept them.

Stripping comments, the control fires and names `bbq_window::worst`.

**Both errors point the same way as a class**: a detector for "nothing
uses this" is a detector whose whole output is an absence, and both
failures made an absence look like presence or the reverse without
either being visible in the result.

### 16.51.3 Left as a sweep, not made a gate

The tree is clean, so a gate would lock that in -- and this detector
needs comment stripping, member-access patterns and a carve-out for a
class's own methods before it says anything true. `evidence.md` draws
the line where this falls: a one-off sweep is read entirely by whoever
ran it, and over-reporting costs them reading time, while a standing
gate accumulates ignore rules until it has been switched off by
instalments.

The script is not kept. What is kept is the result, the control that
makes it mean something, and the two blind spots -- so the next person
sweeping this class starts from a working instrument rather than
rediscovering both.


## 16.52 A test named for behaviour, asserting a field nothing read

Running sec 16.51's search over the two structs it had missed --
`bbq_graph_palette` and `bbq_metrics` -- found
**`bbq_metrics::tick_step_s`**: set for both layouts, asserted about by
two tests, and consulted by no drawing code at all.

The comment above `bbq_ticks_for` says why, and says it about itself:
*"The layout's tick_step_s was right while the window was a constant and
is wrong the moment it can be zoomed."* The step comes from the span and
the plot's width now. The field is a previous generation's, and its
successor is named ten lines away.

**The test is the interesting half.**
`mobile_spaces_its_ticks_further_apart` describes behaviour that really
happens and asserted a number nothing consulted -- so it would have
passed for ever while the axis went wrong. That is `evidence.md`'s *a
test can name the hazard exactly and cover only the safe path*, with the
name doing the covering.

`bbq_ticks_for` has its own header and translation unit now, for the
reason the fetch verdict and the widget pose did: it was in an anonymous
namespace, so nothing could reach it, and the dead field was what the
test could reach.

### 16.52.1 Retargeting the test disproved its own claim

Pointed at the live mechanism, the test **failed**: at a twelve-hour
span a phone and a desktop both land on a three-hour step, because no
rung of the ladder falls between four labels and nine.

So "mobile spaces its ticks further apart" is not true as stated. What
is true is that a phone's step is **never finer**, and is coarser where
a rung falls between the two -- asserted over six spans, with a witness
at six hours where they genuinely differ. The witness matters: an
inequality alone is satisfied by a chooser that returns one constant.

**The old test was not merely testing the wrong thing. It was asserting
something false, and the dead field made it true by construction.**

### 16.52.2 Two controls that did not control anything

The label rule -- a step finer than a day must name the time, or two
ticks in one day print alike -- was sabotaged by choosing the format
from the span, which is the bug the comment records as *"Tue 11, Tue 11,
Wed 12, Wed 12"*. It took three goes.

- **The first assertion was too loose.** It checked that a four-day view
  contains `ddd`, and the broken format is `ddd d`, which contains it
  too. Checking the day was checking the half both versions agree on.
- **The second sabotage was not applied.** A `sed` whose match was never
  verified, read as a pass -- the same trap as a `grep -c` returning
  zero. Every sabotage since asserts its own substitution.
- **The third was applied and too small**, changing one branch of four,
  so the remaining three still named the time. A one-line edit standing
  in for a design mistake reproduced a tenth of it.

Sabotaged properly, the test names the failure precisely:

    a step of 43200 s labels with "ddd d", so two ticks in one day
    read alike

### 16.52.3 The search's third blind spot

The same run reported `bbq_graph_palette` clean, and it is not:
`stale_warning` is still painted by nothing (sec 16.32.3). The detector
counted `&m_palette.stale_warning` in the contrast clamp's list as a
reader.

It is a read, and it is not a USE: the clamp adjusts a colour that
nothing then draws. **A value that is only ever processed looks alive to
any detector that asks who touches it**, which is the third way this
search can lie and the reason its clean answers are worth less than its
dirty ones.


## 16.53 The README counted six gates while the Makefile ran eight

`make style` gained `xml-gate` (sec 16.24.3) and `build-wiring`
(sec 16.39.1, sec 16.40) in two commits today. Neither touched the
README, which went on saying **six** and naming six.

That is `build-and-commit.md`'s rule about documentation riding along
with the code it describes, broken twice in one session by the person
who added the gates -- and it is the countable present-tense claim
`evidence.md` names as the kind that rots, in the file a reader meets
first.

The sentence carries no number now. The list is still there, because a
reader wants to know what is checked, but a missing name is a smaller
lie than a wrong count and the wrong count was what nothing re-derived.

### 16.53.1 Two instruments wrong on the way to one small fix

Neither reached the record as a finding, both because the output was
read rather than repeated:

- **Counting the gates**, `grep -n "^style:"` prefixed a line number, so
  the first token read `318:style-source` and did not match `^style-`.
  Seven, for a list of eight, from a command written to check a count.
- **Comparing the README's options to the program's**, one set carried
  `--` and the other did not, so the intersection was empty and the
  result claimed fifteen documented options the program does not accept
  -- including `--station`. **Absurd on its face, which is the only
  reason it was caught**; a subtler mismatch would have been written
  down.

Corrected, the README shows no option that does not exist, and the seven
it omits are deliberate: the manual is the exhaustive list and
`man_options` gates that in both directions.


## 16.54 Two latent faults, closed by asking which methods have no callers

Sec 16.43's read of `paintEvent` left three latent faults, each judged
unreachable and each written down. Two are now closed, and what found
them was not a re-read of that code: it was **a sweep for declared
methods with no call sites**, which `evidence.md` names as a lens in
its own right -- an interface is only as wired as its least-used
method, and a method that exists, compiles and is obviously correct
attracts no suspicion.

The sweep listed 23 candidates. Most were Qt virtuals, called by Qt and
not by us, which is the expected noise from a probe told to over-report.
Three were real, and one of those -- `stop_auto_refresh` -- was already
documented as knowingly uncalled, in the function itself.

### 16.54.1 `set_window()` is gone

Superseded by `set_layout` for the default span and by `set_view` for
the window the user pans and zooms, so the idea survives twice over.
Its comment carried the reasoning for the default -- a little way back
and a day forward, because the hourly band reaches fifteen days and
drawing all of it compresses today into a few pixels -- and that has
moved onto the fields it describes, which is where the default now
lives.

It was also the only entry point that could set a zero span, dividing
by zero in `seconds_per_pixel`.

### 16.54.2 The readout box now keeps its left edge, and there is a seam

The shrinking loop drops fields while there are **more than two**, so a
plot too narrow for the time and the temperature together leaves a box
wider than the space it has. No position then satisfies both edges, and
the order the clamps run in decides which edge loses. It ran left then
right, so the right-hand clamp won and the box hung off the LEFT --
carrying away the two fields the loop had worked to keep.

`bbq_readout_box_x` is now a free function, and the clamps run right
then left so an unfittable box starts inside the plot and is cut off at
the far end by the widget's own clipping. It reads from the front.

**The seam is the point, not the reorder.** The failing case cannot be
reached from a desktop window, where the box always fits, so a test
driving the widget would have asserted the fitting cases and passed
against either order. A function taking four doubles can be asked the
question directly.

Watched to fail, which is what makes it evidence: with the old order
restored, the test names the case and the number --

    'x >= left' returned FALSE. (exactly as wide as the plot: box
    starts at 38, left of the plot at 40 -- the time and the
    temperature are off the edge)

**And the boundary is tighter than the prediction.** The fault was
expected where the box is WIDER than the plot; the first case to trip
is where it is exactly AS WIDE, because each clamp also holds a
two-pixel margin. Predicting the mechanism and measuring the boundary
are different acts, and only the second produced the number.

### 16.54.3 The sweep and its check shared a blind spot

Worth more than either fault. The probe reported `set_derived_geocode`
as having no callers, and a grep run to verify it agreed.

Both were wrong, and for one reason: **a qualified call to a static
member is spelled exactly like a definition header** --
`bbq_settings::set_derived_geocode(...)` in both places -- and both
instruments excluded that pattern to avoid counting definitions. Two
witnesses, one blind spot, which is `evidence.md`'s corroboration rule
met by checking a probe with a second probe built on the same idea.

What separated them was the line ending: a definition header ends in
`{`, a call ends in `;`. The method has exactly one caller, in
`main_window.cpp`.

`set_geocode_override` survived that correction as genuinely uncalled,
and is NOT a defect: sec 2.6.7 names the ini key and `--geocode` as the
two ways to set the point, so the setter stores exactly what a
hand-edited config would. An unused convenience, not a half-wired
feature.


## 16.55 The readout stopped claiming a moment it could not have

A column is a pixel wide in time, and it holds every sample whose start
falls in it. The value drawn for that column is the MEAN of them, which
sec 3.7 requires -- the trace and the readout are replaced together or
they disagree about the same column. The timestamp beside it was the
FIRST sample's own start, and the comment on the field says why: a
column is a couple of minutes wide, so deriving the time from the
cursor's position put 05:59 in the readout for a sample stamped 06:00.

**Both halves are right and the pair is not, once a column is wide.**
The reader gets one sample's clock time against twenty samples' mean,
and a single time is the most measured-looking thing in the row.

### 16.55.1 The premise was true when it was written

"A column is a couple of minutes wide" was a fact about a graph whose
span was fixed. Sec 16.28 added pan and zoom, and the span is now the
reader's to choose up to a ten-year ceiling.

The arithmetic, which is span over plot width against the finest band's
300 s step:

    span            desktop 900 px      Fold cover 320 px
    24 h default            96 s                  270 s     both under 300
    15 d hourly band      1440 s                 4050 s     multi-sample
    1 year               35040 s                98550 s     multi-sample
    10 y ceiling        350400 s               985500 s     multi-sample

So the default view is honest on both, though the cover screen clears
the band by a tenth rather than by the factor sec 16.43 recorded. Every
zoom-out past about a day is not.

**This is the shape `working-practice.md` names**: a rule written under
one configuration, never tested against the question it was actually
answering, and a second configuration revealing it rather than causing
it. The zoom did not make that comment wrong. It made it checkable.

### 16.55.2 The project had already decided this under another name

Sec 13.2 stops drawing the sample marks once they would crowd: at a
zoom where twenty share a pixel they merge into a band of ink that
claims a density of measurement nobody made, and **absent dots say
"zoomed out" while smeared dots say something false**.

One timestamp printed beside the mean of twenty is that same claim in
text, where it is harder to notice. So this needed applying rather than
deciding, which is the cheaper of the two -- and it was found by
looking for what else in the tree chooses between the same two answers,
not by looking for the rule by name.

Where it differs: the marks had no way to say "this is a summary", so
absence was the only honest answer available. The readout is text and
can be explicit, so it is: `bbq_readout_time_label` returns the sample's
own stamp for one knot, `12:00-18:00` within a day, and `7 Sep-18 Sep`
across them -- because a column at the ten-year ceiling spans about
eleven days, and `Mon-Mon` would be true of two Mondays and useful
about neither.

### 16.55.3 Whichever assertion runs first is the only one proved

The test pinned the exact spellings and then asserted the relationship
that survives a change of format. Sabotaged, it failed on the first
`QCOMPARE` -- which aborts the function, so the relationship assertion
never ran and the sabotage proved nothing about it.

Reordered, the durable one fires:

    'many != one' returned FALSE. (2 sample(s) spanning 300 s read as
    "12:00", the same as a single sample -- the mean is wearing one
    sample's timestamp)

**A test with two assertions has one witness under sabotage**, and it
is whichever comes first. Ordering is not presentation.


## 16.56 The day furniture drew a barcode at a year

Sec 16.55's lens, re-pointed: a comment justifying itself with a
quantity another feature can now change. The day dividers and the day
names had no crowd rule, and the span became the reader's to choose in
sec 16.28.

At a one-year span on a 900-pixel window it is 365 dividers across
about 780 pixels -- **one every two pixels**. The plot renders as a
barcode with the names smeared into an unreadable strip along the top,
and the fifteen days of real data are a thin spike in the middle of it.
Sec 13.2's sentence about the sample marks describes it exactly:
structure that claims a regularity nobody measured. The marks
themselves were correctly absent in the same picture, which is what
made the omission obvious once it was looked at.

### 16.56.1 The threshold came out of the code's own comment

Not a number chosen here. The name loop already says a divider without
a name **"only says something changed here"** -- so the two stand or
fall together, and what decides both is whether a name still fits
between one midnight and the next.

`bbq_day_furniture_fits` takes the closest gap between midnights in
pixels and the widest name about to be drawn, both measured from the
frame in hand, so the rule follows the font and the display rather than
an assumption about either. The sixteen days of real data keep their
day names on a desktop and on the Fold's cover screen; a year loses
them on both. The axis ticks label themselves at every span, so a wide
view still says where it is -- nothing goes but the hatching.

### 16.56.2 The control refused the first instrument

The test counted pixels matching `day_divider` and asserted none at a
year, with the three-day span as a positive control. **The control
failed**: no divider pixels at three days either.

A divider is a one-pixel line at a fractional x, so nearly all its ink
is an antialiased blend of the line and whatever is under it, and the
pure colour is almost never written. The counter was measuring
something that barely exists.

**The available fix was to loosen the tolerance until the control
passed**, which is fitting the instrument to the answer -- and it would
have produced a test that passed with the drawing deleted, since the
crowded assertion is an assertion of absence. The test asks the
function instead, and the end-to-end half is a screenshot at each span,
which is how this project checks drawing anyway.

### 16.56.3 A duplicate option, caught by the man page

Shooting a chosen span needed an option, so one was written: `--span
H`. **`--view SPAN[,FROM]` already existed and does exactly that.**

The cause is worth keeping. `usage()` in `main.cpp` was read, and
`--view` is one of the seven accepted options deliberately absent from
it -- a fact established in this same session, by the sweep that
confirmed the manual is the exhaustive list and `man_options` gates it
both ways. **The finding was already in hand and the wrong document was
consulted anyway.** It cost nothing because the duplicate was noticed
while editing the manual, which is the one file that could not omit it.


## 16.57 The window scan ran once a frame, and grew with the archive

Same lens as sec 16.55 and sec 16.56 -- a comment justifying itself
with a quantity another feature can now change -- pointed at the last
member of the class. The grill windows are drawn per unit of time, and
the scan that finds them sat inside `paintEvent`.

Its comment said the scan covers "at most a week or so at a ten-minute
stride, which is cheap". Two things had moved under that.

**What is loaded is three times the view span.** `load_observations`
takes the view and a margin of one span either side, so the composite's
extent follows the reader's zoom rather than a week. Sec 13.1 promises
that "only the visible window is loaded ... however much of it
accumulates", and that promise is kept in shape -- the bound is the
view -- but the view stopped being bounded when pan and zoom arrived.

**And "cheap" was never measured.** It is now, over the fixture, ten
scans each:

    3 days of span         2.2 ms per scan
    30 days               18.8 ms per scan
    365 days             195   ms per scan

Linear in the span, at about half a millisecond per day of it. Sec 13.1
budgets a whole paint at 7.6 ms against a sixteen-millisecond frame, so
today's composite -- sixteen days of forecast plus whatever history is
loaded -- already spends more than that budget on this one scan, and a
drag repaints on every mouse move.

> **The cache this section adds was correct and was being emptied a
> frame before every read** (sec 16.115). `set_composite` is what
> forgets the windows, and the view_changed handler called it on every
> mouse move -- 120 recomputes over 125 frames, measured on the phone.
> A reader stopping here would believe the cost was gone; it was, and
> then it was paid again by another route for months.

### 16.57.1 The fix is caching, because nothing about the view enters it

Sec 16.30.1 settled that the scan runs over the data rather than the
viewport, so that scrolling cannot change how good the program says an
afternoon was. That decision is what makes the cache safe: the result
is a function of the composite alone, and the zone comes out of the
composite too, so `set_composite` is the only place it has to be
forgotten.

`grill_windows()` is public because the test asks it directly. **A
cache that never invalidates agrees with a fresh scan**, which is the
half that is easy to assert and proves nothing; what catches it is
replacing the composite and requiring the answer to have changed.
Sabotaged by deleting the invalidation:

    'graph.grill_windows().size() == wanted_second.size()' returned
    FALSE. (after replacing the composite the graph reports 3
    window(s), the new data has 5 and the old had 3 -- the scan was
    not forgotten)

### 16.57.2 A citation that pointed at the wrong section

The comment above the reload guard said a database query per frame is
"exactly the kind of thing sec 14.1 is about". Sec 14.1 is *Two things
the discovery endpoints lie about*. The section it means is sec 13.1,
*What "snappy" costs*, which is where the frame budget lives, and it now
says so.

**A section number is an identifier, and identifiers are the thing this
workspace has learned not to complete from memory.** Nothing breaks
when one is wrong -- it costs the next reader a search and a shrug,
which is why it survives.


## 16.58 The command line took the next flag as a value

Which files no test links, counted rather than assumed: **24 of 28**.
The four left out are `main.cpp`, `net/probe.cpp`, `net/tls_backend.cpp`
and `wu/fetch_once.cpp` -- and the first is the biggest at 910 lines,
holding the argument parsing every invocation goes through.

`option_value` returned the argument after the option, unconditionally.
So `--station --geocode 59.3,18.0` set the station to the literal
string `--geocode`, and the program answered:

    observed   FAIL  no data (HTTP 204) -- for the observed band this
    usually means the station is unknown or has reported nothing

Which is TRUE of the string it was handed, and nothing to do with the
mistake the reader actually made. **Sec 14.1 records this exact shape as
somebody else's fault** -- a message naming a parameter that is present
sends the reader to check the thing that is right -- and this program
had its own.

### 16.58.1 A double dash, because a value may begin with one

`bbq_option_value` now returns nothing when the next argument starts
with `--`. Not with `-`: `--geocode -33.9,18.4` is Cape Town, and
`--cursor -1` is how the readout is cleared, so a single-dash test
would break two cases the program exists to serve. Both are in the
test.

It cannot tell "given without a value" from "absent", and does not try.
The callers already handle absence by falling back to the stored
setting, so what this buys is that a typo stops being read as data;
saying which of the two happened wants a different return type and
seventeen call sites agreeing about it. **Recorded as a limit rather
than left to be rediscovered.**

### 16.58.2 The extraction is what made it testable

Four lines in an anonymous namespace in a file no test links cannot be
asserted about at all. `src/cli/options.{h,cpp}` and a `test_cli`
suite -- the thirteenth, since the suite's rule is one binary per area
so a failure names its subject. Sabotaged by restoring the old return:

    'station.isEmpty()' returned FALSE. (--station took "--geocode" as
    its value)

### 16.58.3 The other parser was checked, not assumed

`wants_service` reads argv directly before any QApplication exists, so
there are two argument readers in this program and a fix to one says
nothing about the other. It only tests for the presence of
`--android-service` and takes no value, so it cannot carry this fault.
**Enumerating the population is the whole of that check**, and it cost
one read.


## 16.59 Two failures, one line, printed twice

`--fetch-once` against a silent station reported this, run after run,
all through the session that eventually looked at it:

    observed   FAIL  no data (HTTP 204) -- ...
    observed   FAIL  no data (HTTP 204) -- ...

**Neither the duplicate-looking pair nor the count was wrong.** Two
observed requests go out per round -- the day in progress, and the
backfill day behind it, which `backfill_day_wanted` puts at yesterday
-- and a station that has reported nothing fails both. Both carry
`bbq_wu_product::observed`, so both print the same name, and the
message had nothing else to separate them by.

A reader who takes that for a repeat is right about the text and wrong
about the facts. It now reads:

    observed   FAIL  no data (HTTP 204) for 20260907 -- ...
    observed   FAIL  no data (HTTP 204) for 20260906 -- ...

`current` still prints without a date, because its request has none.

### 16.59.1 What was checked before changing anything

- **Whether the verdict double-counted.** `bbq_fetch_verdict` tests
  `failures == 0`, so two failures for one band cannot move it off
  `complete` any further than one would. No defect.
- **Whether the two requests are the same day.** They are not; the
  backfill asks for yesterday. Had they been, the finding would have
  been a wasted request rather than an ambiguous message, and the fix
  somewhere else entirely.
- **Whether the collapse is deliberate elsewhere.** It is:
  `current_station` and `current_point` both print `current` on
  purpose, being two routes to one answer.

### 16.59.2 The suffix case is why it is a parameter reader

`bbq_wu_query_parameter` splits on `&` and matches a whole name. A scan
for the text anywhere would find `date=` inside `updateDate=19990101`
and return the wrong day -- **worse than returning none, since telling
two days apart is the entire purpose.** That case is in the test, and
sabotaging the match to `contains` fails it.

The query is a plain string built by concatenation at this point, not a
`QUrlQuery`, so a string scan is reading what is actually there rather
than reconstructing it.


## 16.60 A debug package with nothing in it, and the fix that cost 90 KB

A from-clean verification pass -- `veryclean`, build, `make -j12
tests-build`, the suite, `make deb`, lintian -- after a day of changes
that added a source directory, a thirteenth test binary and three
project files. Everything held: no warnings, 13 binaries under `-j12`
with no undefined-symbol race, 194 tests, nothing left in the parent.

Lintian reported one thing that was not the known
`initial-upload-closes-no-bugs`:

    W: bbq-predictor-dbgsym: debug-file-with-no-debug-symbols

The release build carries no `-g`, so `dh_strip` built a `-dbgsym`
package out of nothing: a build-id link and no symbols, 24 KB
promising a backtrace it could not give. `DEBUG_INFO=1` adds qmake's
`force_debug_info`, and `debian/rules` asks for it.

### 16.60.1 The switch silently reverted the size rule

**`force_debug_info` does not add `-g` to the release flags.** It
switches qmake to `QMAKE_CXXFLAGS_RELEASE_WITH_DEBUGINFO`, a different
variable that defaults to `-O2 -g` -- and this project patches
`QMAKE_CXXFLAGS_RELEASE` only. So the packaged build went to **-O2**,
against the global rule to optimise for size, by way of a switch whose
name says nothing about optimisation.

    CXXFLAGS = -pipe -O2 -g -std=gnu++1z ...

Both `.pro` files patch the debug-info variant now, and the same run
reads `-pipe -g -Os`.

### 16.60.2 What caught it was measuring the artifact

**Lintian went green on the broken version.** The warning it was
raised for was gone, the dbgsym was full of real symbols, and the
shipped binary was correctly stripped -- every check that had been
asked for, passing.

What did not fit was the shipped `.deb` growing 25 KB. Following it to
the binary inside: **388,784 bytes to 478,896, up 23%**, for a change
that was supposed to leave it untouched -- and a comment had just been
written in the Makefile saying it did.

Corrected, it is 388,784 again, byte-for-byte the size of the build
before any of this. The dbgsym is 4.6 MB and holds four debug sections;
the shipped binary holds none.

**A green gate answered the question it was given.** The size was not
in that question, and nothing would have raised it -- the number came
from a listing printed on the way past.


## 16.61 The probe could not pass

Run on a machine with nothing wrong with it, `--probe` said:

    probe: FAIL weather.com api  error 204 (Host requires
           authentication), HTTP 401
    probe: 1 of 6 failed

and exited 1. It had always said that, and would have said it on any
machine, because **that target is asked with `apiKey=0` on purpose**:
the probe is about reachability and TLS, and requiring a real key would
make it unrunnable on a machine that has not scraped one -- which is
exactly the machine somebody is probing.

So 401 is the CORRECT answer there and proves the host answered.
`QNetworkReply` calls it `AuthenticationRequiredError`, the check was
`error() == NoError`, and a target that could never pass reported a
failure and set the exit code on every healthy run.

**A diagnostic that always cries wolf is one nobody reads** -- the same
argument `build-and-commit.md` makes for deactivating a workflow rather
than leaving its badge red, met inside a program.

    probe: OK   weather.com api  HTTP 401, 135 bytes (asked with no
           key, so this is the host answering)
    probe: 0 of 6 failed

### 16.61.1 Named exactly, not "any answer"

`reached_status` is 401 for that target and zero everywhere else, so a
500 or a 403 from the same host stays a real finding. Accepting any
HTTP status would have removed the false alarm and the probe's ability
to report a broken provider with it.

### 16.61.2 Watched failing, on the real thing

There is no test: `net/probe.cpp` is one of the files no suite links,
and the predicate under it is two lines whose whole content is what a
live server replies. The evidence is the pair of runs -- `1 of 6
failed`, exit 1, then `0 of 6 failed`, exit 0, against the same network
minutes apart. **That is the same discipline as a sabotage run and not
a weaker one**: the failure was observed before the change rather than
constructed after it.

### 16.61.3 One line above the summary is Qt's, and is expected

    qt.network.http2: stream 1 finished with error: "Host requires
    authentication"

The probe turns on `qt.tlsbackend.ossl` and `qt.network.ssl` debug
deliberately; this is not one of those, it is Qt warning about the 401
at its own default level. It is left alone -- silencing Qt's network
warnings to tidy a diagnostic would hide the next real one -- but it
reads as a contradiction of the `OK` line beside it, so it is recorded
here rather than rediscovered.


## 16.62 Eight gates, one plant each, and a harness wrong three times

`make style` runs eight gates. Each was written with a reason and some
carry their own controls, but they had never been asked the question
this workspace asks of everything else: **make it fail, and watch.**

Done in a CLONE rather than in the tree, because another session is
committing here and planting faults in shared files to revert them is
how somebody else's work gets lost.

    style-source    a space-indented line in C++              CAUGHT
    style-xml       a double dash inside an XML comment       CAUGHT
    style-exits     an undocumented exit code                 CAUGHT
    style-palette   a curve colour that fails the floor       CAUGHT
    style-signals   a signal nothing listens to               CAUGHT
    style-docs      a markdown link to a missing file         MISSED
    style-man       an option in usage() and not the manual   MISSED
    style-wiring    a header dropped from the project file    MISSED

### 16.62.1 All three misses were the harness

**Not one gate was at fault.** Each plant had been aimed at what the
gate's NAME suggested rather than at what it checks:

- **style-docs** checks backticked paths in TABLE ROWS only, and says
  why: prose names `main.c` as an example, and checking it produced
  dozens of findings across every project with none of them real. A
  markdown link in prose is outside its remit by design. Re-planted as
  a table row: CAUGHT.
- **style-man** reads `option_value(...)` CALL SITES, not the usage
  text -- the source of truth for "an option this program accepts" is
  the code that reads it. Re-planted as a real call: CAUGHT.
- **style-wiring** was planted twice more before it was aimed right.
  First on a header that turned out to be named in `test_window.pro`
  as well, then on one genuinely named nowhere else: CAUGHT.

`evidence.md` says that when a result surprises you the apparatus is
usually where the error is. Three for three, against eight gates that
were all correct.

### 16.62.2 One real gap, found by a plant that was wrong

The first `style-wiring` plant removed `src/cli/options.h` from
`bbq-predictor.pro` while `test_cli.pro` still named it, and the gate
stayed green -- correctly, by its own question, which is whether a
header is named in ANY project file.

**That question misses the header named by a DIFFERENT project than the
one compiling it.** A header listed only in a test project rebuilds
that test; the application compiling the same source tracks nothing and
links a stale object. It is sec 16.39.1's fault exactly, one project
file along -- and that one cost a sabotage run that silently passed.

The gate now asks per unit, where a unit is a `.pro` plus the `.pri` it
includes. **The `.pri` is what makes the unit the right grain**: read
alone, every test project appears to include a dozen headers it never
names, and all of them would be false.

Measured before it was added: **zero across all fourteen units**, so it
guards a state the tree is already in. Then proved able to speak, on
the plant that started it:

    bbq-predictor.pro: compiles a source that includes src/cli/options.h
    and does not name it, so qmake tracks no dependency for THIS project


## 16.63 The two observed checks were swapped, and a test said so

`--history` reports the archive: **6 observations, earliest 2026-08-08,
and 1534 forecasts awaiting a check.** The verification half of this
project -- its whole reason to exist -- has produced nothing in a month.

Chasing that turned up two separate things. The station is one and
belongs to the holder. The other is a defect here.

### 16.63.1 The symptom: a healthy station called silent

Fetching a station for the first time reported:

    observed   FAIL  ILIDIN21 has not reported for 9 h 25 min

Two live stations reported **the same 9 h 21 min** in one round, which
cannot be a property of either. Instrumented in a clone rather than in
this tree, because another session is committing here:

    PROBE station=ILIDIN21 backfill_valid=0 rows=288
          first=2026-09-05T22:04:59Z newest=2026-09-06T21:59:53Z
          now=2026-09-07T07:25:24Z behind=33931s

**288 rows is a whole day at a five-minute cadence, ending seven
seconds before its day did.** A perfect backfill reply, announced as a
station that had stopped reporting.

### 16.63.2 One member for two requests in flight

The observed band issues two requests a round -- the day in progress
and the backfill behind it -- and both replies arrive in one handler
carrying `bbq_wu_product::observed`. Which was which came from
`m_backfill_day`, set just before the backfill went out and cleared
when read.

**One slot cannot answer for two outstanding requests.** Whichever
reply landed first consumed it, so the checks were SWAPPED:

- today's part-day was measured against yesterday's end, where it
  cannot be short, so that check always passed;
- yesterday's complete day went to the staleness branch and was called
  silent.

The second is the visible half. The first is the expensive one: **the
truncated-day check that sec 12.13.1 cost an archive and several hours
to write never ran on a backfill at all.**

The reply knows which day it holds. A series whose newest sample
predates the start of today is a day that has ENDED, so
`bbq_observed_day_has_ended` decides it and the member is gone -- no
shared state, no ordering to get right.

### 16.63.5 The rest of that class, swept

One member correlating two in-flight replies is a shape, so the
population was enumerated rather than left to turn up again:

- **observed and its backfill** -- the fault above, now decided from the
  reply's own data.
- **the pinned queue** -- correct, and the pattern was sitting in the
  same file: `dispatch_pinned` refuses while `m_pinned_in_flight` is
  set, takes one at a time, and clears the slot on BOTH the success and
  the failure path.
- **met.no, Open-Meteo and the WU client** -- no members at all; each
  reply handler captures its own reply, so there is nothing to share.

Five instances, one broken. **The right answer was already in the file
that had the wrong one.**

Confirmed on a live station whose backfill fires: IENSKE4 returned 399
samples spanning yesterday and today, and said nothing at all.

### 16.63.3 A test named the fault and could not see it

This was already in `test_feed`, word for word:

> And a BACKFILL is not judged this way. Yesterday's newest observation
> is a day old by definition, so the same series would be called quiet
> on every single backfill **if the two checks were confused**.

It then set `feed.m_backfill_day = yesterday` by hand and called the
check. **So it asked whether the check works when its caller gets the
day right, and the caller was the thing that got it wrong.** It is
`evidence.md`'s rule exactly: a test that arranges the state its caller
fails to arrange cannot see a wrong caller. It arranges nothing now,
and fails under sabotage.

A second test had encoded the bug as intended behaviour -- "a second
call is judged as today's fetch instead ... that is the correct reading"
-- describing the member being cleared. It asserts the stronger
property now: the same reply judged twice gets the same answer, because
nothing is remembered between calls.

### 16.63.4 The station is the holder's to decide

Not a defect, and the numbers are worth having. The configured station
is `ISTOCK822`, set on 2026-08-28. Asked directly it answers HTTP 204
for today, for yesterday and for the current reading: no data at all.
It is also **not among the ten stations the archive has discovered
nearby**, the closest of which is 0.1 km away.

    ISTOCK822   204 for every request
    ISTOCK877   688 samples, 09-04 22:04Z..09-07 07:24Z, reporting now
    IJOHAN69    398 samples, reporting now

That is why 1534 forecasts sit unverified: a forecast is only checked
once the hour it predicted has been observed, and nothing is being
observed. **Which station to watch is the holder's choice**, so it is
recorded here rather than changed.


## 16.64 A unit file is a caller, and the one nobody watches

The station switch fixed the data source. Asking what would keep the
archive advancing afterwards turned up the state of the machine and one
gap in the gates.

**Nothing fetches on a schedule here.** The package is not installed and
no unit exists on this machine, so the archive advances only while
somebody has the applet open -- which is precisely the complaint sec
15.6 was built to answer.

**And installing it would not fill the archive the applet reads.** The
timer's service runs as its own user with `StateDirectory=bbq-predictor`,
so it writes `/var/lib/bbq-predictor/history.sqlite` while the applet
reads one under `$HOME`. That is sec 15.6's recorded open question --
whether the two should be one store, and which way the sharing goes --
arriving in practice rather than in theory. Left for the holder.

### 16.64.1 What the packaging invokes was checked by nothing

The unit's `ExecStart` passes `--fetch-once`, `--station` and
`--history-path`. All three are real, verified by reading. Nothing
enforced it.

`man_options` already compares the options the program accepts against
the manual, in both directions. A unit file is a third list of the same
options and **the only one whose failure nobody sees**: the service runs
offscreen, on a timer, as another user, and its stdout goes where sec
17.4 says nothing reads. An option renamed in the program and not in the
unit fails there and only there, and the symptom is an archive that
quietly stops advancing -- the exact thing that was being investigated
when this was found.

The gate reads `Exec` lines from `packaging/systemd/*.service` and
requires every option in them to be one the program accepts. Its control
provokes the new comparison as well as the two old ones, since a check
that catches one direction reads exactly like one that catches all
three. Proved by renaming the option in the unit:

    man-options: --history-file is passed by a systemd unit and the
    program does not accept it

**It does not check the other direction**, and that is deliberate: the
program accepts twenty-two options and a unit is expected to pass three.
An absence there is a fact about packaging, not a defect.


## 16.65 The whole chain ran, for the first time

Switching the watched station to one that reports turned the project's
central sequence on end to end: observe, verify, correct, and say so.
Recorded because it had never happened before, and because the numbers
are the first real measurements this archive has produced.

**The record line, which had read "record: none yet" for as long as it
has existed:**

    record: hourly @2d bias -0.5 C, MAE 0.7, rain skill -0.28,
            verdict +/-0.07 (n=29)

It agrees with the archive, which is the point of it: `--history`
reports `hourly at 2d: n=29 bias=-0.48 MAE=0.69`.

**And the bias-corrected overlay is drawn**, in a week-wide view, for
the first time. `bbq_correction_minimum` is 20 comparisons per bucket
and several buckets now clear it.

### 16.65.1 The correction tracks the measurement rather than offsetting

Worth checking rather than assuming, since a constant offset and a
per-bucket correction look alike at a glance. Temperature bias by lead,
for the band that feeds the forward curve:

    hourly at 1d    n=5   bias -0.40
    hourly at 2d    n=29  bias -0.48
    hourly at 4d    n=33  bias -1.39
    hourly at 7d    n=23  bias +0.17
    hourly at 7d+   n=62  bias -0.11

The drawn gap follows it: narrow across Tue and Wed, widest around Fri,
which is four days out. A single offset would have been uniform.

### 16.65.2 What the first numbers say

- **Wind is biased high by a lot.** +4.2, +7.4, +5.9, +5.7 and +11.0
  km/h across the lead buckets, consistently one direction. That is the
  expected shape for a sheltered garden station measured against a model
  for open terrain, and it is the largest signal in the archive.
- **Rain skill is negative at most leads** -- -0.14 at 1d, -0.28 at 2d,
  -1.69 at 7d+ -- because the bands say 10-40% on days that stay dry.
  Honest, and the reason a Brier baseline is reported beside it.
- **Sample counts are small**, 5 to 62, all from one day's worth of
  verification. Nothing here is a conclusion about a provider yet.

### 16.65.3 The negative-wind hazard was already handled

An 11 km/h downward correction applied to an 8 km/h forecast would give
a negative wind speed. It cannot: rain and wind are both floored at
zero where the correction is applied, and the comment there says why --
"there is no negative wind", the same clamp sec 3.11.2 puts on the
drawn curve. Checked because the wind bias made it reachable for the
first time, and found already closed.


## 16.66 The refusal said more than it enforced

`--seed-verification` writes invented statistics so the correction and
the record line can be exercised without waiting weeks for real ones.
It printed:

    seed: refusing to write invented statistics to the real archive.
    seed:   give --history-path with a scratch file.

**What it enforced was that SOME path had been given.** Naming the real
archive outright went straight through, and so did any other spelling
of it. The message and the check were two different sentences, and the
message is the one anybody reads.

That mattered little while the archive held six observations for a dead
station. It matters now: sec 16.65 has real measurements in it, and
invented rows mixed into them would not be distinguishable afterwards
-- the seeding tool's own output says "THESE ARE INVENTED", which is
true of what it prints and not of what it stores.

### 16.66.1 A string compare would have been the same guard again

One file has many spellings. `bbq_history_is_same_file` resolves both
sides -- canonical where both exist, so a symlink and a `./` path are
recognised, absolute otherwise, because a scratch file that does not
exist yet is the ordinary case and still has to compare.

`bbq_history_default_path` came out of `bbq_history::open`, which
derived it inline. Two callers need it now and only one of them opens
anything, and a second copy of the derivation would be a second thing
to be wrong.

### 16.66.2 Tried against the real archive, which did not move

    no --history-path            refused
    the real archive by name     refused, and named it back
    ./history.sqlite from its
      own directory              refused

    archive: 1093632 bytes before, 1093632 bytes after

And the legitimate use still works: 504 synthetic rows into a scratch
file, which is what the tool is for.

Sabotaged to a string compare, the dotted-path case fails -- the
spelling a person would most plausibly type from inside the directory.


## 16.67 Two numbers that agree cannot separate the columns they came from

The archive's statistics were pinned by a fixture using errors of +10
and -10. It exists to show what sec 12.3 says -- a forecast that looks
perfect by bias alone -- and for that it is exactly right: bias 0
against MAE 10 is the whole point.

**But +10 and -10 also make MAE and RMSE both 10.** Two numbers that
agree cannot separate the columns they were read from.

Measured on the live archive first, which is what prompted looking. All
111 verification rows satisfy `MAE >= |bias|` and `RMSE >= MAE`, and one
row re-derived by hand from its stored sums -- extended, 7d, count 23 --
gives bias -1.03, MAE 1.67, RMSE 2.37, matching what `--history` prints.
The store is consistent and the display agrees with it. Neither fact
says the right COLUMN is being read.

### 16.67.1 The fixture that separates them

Errors of +2 and -4: bias -1, MAE 3, RMSE sqrt(10). All three distinct,
and computed by hand rather than from the code, which is what makes it a
second witness rather than the same one twice.

Sabotaged by reading RMSE from the absolute-error column -- a plausible
slip, since the two are adjacent in the same SELECT:

    'std::abs(score.root_mean_square_error - std::sqrt(10.0)) < 1e-9'
    returned FALSE. (RMSE is 3, and sqrt(10) = 3.16228 -- if it equals
    the MAE of 3 it was taken from the wrong sum)

**Exactly one test failed.** The other 196, the +10/-10 fixture among
them, passed against code reading the wrong column. That is the
measurement this entry is for: not that the new test works, but that
the suite was green while the statistic was wrong.

**A first sabotage attempt did not compile**, which is the same as no
sabotage at all -- a broken build and a check that cannot fail are
indistinguishable from the output. The second was written to compile
and be wrong, which is the only kind that proves anything.


## 16.68 The same blind spot, found by looking for its shape

Sec 16.67's fault -- two numbers that agree cannot separate the columns
they came from -- is a shape, not an instance. Swept for mechanically:
within each test function, collect the QCOMPARE expectations that are
plain numeric literals, and report any literal expected for more than
one thing.

Fourteen hits, and most are the assertion rather than a weakness.
`step_holds_its_value` expects 20.0 at two points BECAUSE a step holds
its value; a window test expects 3600 from the control and from the
graph because their agreeing is the property. **Equality is a finding
only where the two things are supposed to be able to differ.**

Two were sec 16.67's own instances, now covered.

### 16.68.1 The one that was a real gap

`a_chance_forecast_is_scored_by_occurrence_not_by_error` expects **1**
for four different things: the bin count, the score count, the rainy
count, and what `verify` returned. Its distinct values -- Brier 0.09,
base rate 1.0, bin 7 -- discriminate well. The four 1s do not.

**`rain_count` was asserted in exactly one place in the whole suite,
in a fixture where it equalled the bin's total, and that bin's own
`count` was never asserted at all.**

The pair is user-facing. Every reliability line reads "said 20%, rained
4% (n=27)", and both halves come out of one row as `rain_count` over
`count`. Anything returning the total for the rainy number passes the
suite and prints **"rained 100%"** on every line ever after.

Two forecasts in one bin, one wet and one dry: count 2, rain_count 1,
observed rate a half, nominal 0.7. Four numbers, no two alike.

Sabotaged by reading `rain_count` from the total column:

    'bin.rain_count == 1' returned FALSE.

**Exactly one test failed**, and the pre-existing rain_count assertion
was not it -- the same result as sec 16.67, from the same cause, which
is why the sweep was worth running rather than the fix worth repeating.


## 16.69 CI, and the dependency list that disagreed with itself

`build-and-commit.md` settles that no Actions bill is ever paid, and
that a repository's visibility is worth **re-checking rather than
assuming** because CI becomes free the moment one goes public.

Checked: `gh repo view --json visibility` says **PUBLIC**, and this tree
had no workflow at all. Seven of ten siblings carry exactly one. That
makes adding it the first branch of `harmonization.md` -- small, local,
matching what the others already do -- rather than a pattern anybody has
to agree to.

The shape is hydra's, adapted: a gates job that needs only python3 and
finishes in seconds, and a build job in a `debian:trixie` container so
CI compiles against the same Qt as the machine the code is written on.

### 16.69.1 Writing the list down is what found the disagreement

`README.md` said the build "Needs Qt 6 (widgets and network)". The
project file says `QT += widgets network sql` and `QT += positioning`,
and `debian/control` names `qt6-base-dev`, `qt6-positioning-dev`,
`libgl-dev` and `pkg-config`.

**A reader following the README could not build this program**, and if
they got past that, `libqt6sql6-sqlite` is a RUN TIME dependency -- the
driver is loaded rather than linked, so it appears in no ELF header,
nothing in a successful build mentions it, and without it the archive
cannot be opened at all.

hydra's workflow carries the same lesson in a comment: the same list
lives in the README and in `Build-Depends`, and they were missing three
packages between them until somebody wrote it down and compared. This
is that, exactly, in a second tree.

### 16.69.2 What each job refuses to pass vacuously

- **The document gate** has no floor of its own, so the job asserts
  `project.md` is thousands of lines. The source gate needs none: its
  own `.style-gate.toml` refuses a short file list.
- **The SQLite driver** is checked by name on disk, because nothing
  else in the job would notice it missing.
- **The suite runs as an ordinary user.** A container job runs as root,
  and for uid 0 permission bits are advice -- so every assertion of the
  form "this write should be refused" could not fail.
- **Every suite in the tree actually ran**, comparing the count `make
  test` prints against the number of `test_*.pro` files. Both sides are
  derived, so neither goes stale when a suite is added. Verified
  against a real log before being committed: 13 and 13.

That last one's limit is worth stating: it catches a suite that was
built and did not run, not one deleted outright, since then both sides
fall together. `build_wiring` covers the other half by refusing a
`test_*.pro` that `tests.pro` does not name.


## 16.70 The first CI run found a defect in seventy seconds

`--version` and `--help` sat below `QApplication app(argc, argv)`, under
a comment saying they were "answered before anything is constructed, so
both work without a display -- which is what makes them usable from a
build chroot or a CI job that has no X or Wayland session."

**The premise was about WIDGETS and the fault is the APPLICATION
object.** Constructing a QApplication loads a platform plugin, and where
none can be loaded it does not fail, it ABORTS. So the two options every
tool is expected to answer anywhere died with SIGABRT on exactly the
machine the comment named -- and the machine that found it was a CI job
with no X or Wayland session, sixty-eight seconds into the first run
this repository has ever had.

    X The build produced a binary that runs      exit code 134

Reproduced locally by denying it a display, which is the only reason it
had gone unseen: every command in this session set
`QT_QPA_PLATFORM=offscreen` out of habit.

They are answered from raw argv now, above the application object, and
need nothing from Qt but a QTextStream.

### 16.70.1 It is not only those two

Measured, with no display and no offscreen platform:

    --version    SIGABRT      fixed
    --help       SIGABRT      fixed
    --probe      SIGABRT      OPEN
    --history    SIGABRT      OPEN
    --stations   SIGABRT      OPEN

**The manual says `--probe` "Runs before any widget is built, so it
works headless"**, and sec 11.6's comment in the source says it runs
"anywhere -- including on a phone". Both are false for the same reason
the other comment was, and `--probe` is the one a person reaches for
over ssh when nothing else works.

The packaged service does not hit this because its unit sets
`Environment=QT_QPA_PLATFORM=offscreen` -- a workaround that has been
holding the defect out of sight.

**~~The fix is choosing the application class from argv.~~ Done, sec
16.71.**

### 16.70.2 The gate caught its own blind spot immediately

Lifting the two reads into a `has_flag(argc, argv, ...)` helper moved
the literals one indirection along, out of the `qstrcmp` form
`man_options` knows. It went from twenty-two options to nineteen
without the program changing what it accepts, and said so:

    man-options: --version is documented but not accepted

That form was itself added after the same failure -- twenty-one
reported against twenty-two accepted, when the Android service entry
first read a flag from raw argv. **The gate has now been wrong in the
same way twice and caught it both times**, which is what a gate whose
question is "what does the program actually accept" is for.


## 16.71 Every diagnostic runs without a display now

Sec 16.70 fixed `--version` and `--help` and recorded the rest as open.
The rest are done, and the shape is the one the Android service entry
has used all along: **decide from raw argv, then build the application
object that suits the answer.**

    --probe    --fetch-once    --seed-verification
    --search   --discover      --stations           --history

get a `QCoreApplication`; anything that draws -- the window, `--shot`,
`--tray-icon` -- gets a `QApplication`. Measured against a shell with
`DISPLAY` and `WAYLAND_DISPLAY` unset and the platform left at `xcb`:
all of them exit 0 and print their reports, where every one of them
aborted before.

`--history-path` is deliberately NOT in that list. It is a value for
the others, and a `--shot` aimed at a scratch archive still draws; the
flag test is exact, so it cannot match by prefix either.

### 16.71.1 The diagnostics had to move above the window

They sat AFTER `bbq_main_window window;`, which is why they needed a
display however the application object was chosen -- constructing a
QWidget needs one on its own. None of them touches `window` or `tray`,
asserted before the move and again after, so they lift cleanly to just
below where the options are read.

`setQuitOnLastWindowClosed` and the accessibility factory went the
other way, down into the drawing path: the first is a QApplication
static that also asks the tray whether it exists, and the second
installs an interface factory for widgets that a headless run never
makes.

### 16.71.2 A call this restructure deleted, caught by an assertion
### written for something else

The first edit's match text ran from `QApplication app(argc, argv)`
through `bbq_install_accessibility_workaround();`, and its replacement
did not put that call back. **The build stayed green**, because nothing
tests that `main` calls it -- `evidence.md`'s "a correct function is not
a working feature", with the function correct and its only caller gone.

What caught it was `assert s.count(old) == 1` in the NEXT edit, looking
for a comment block that no longer existed. The accessibility
workaround exists for a real crash: a Qt Widgets application on Android
aborting whenever it opens a secondary window while an accessibility
service is running, which is to say for the people who most need the
screen described to them.

**A mechanical edit needs its invariant checked even when the invariant
is "this line still exists".** The assertion that saved it was written
to locate text, not to protect anything.

### 16.71.3 The manual now gives the right reason

It said `--probe` "runs before any widget is built, so it works
headless". True premise, false conclusion, and the conclusion is what a
reader acts on. It names the application object now, and lists the
other six options that share the property.


## 16.72 A gate for the calls whose loss is silent

Sec 16.71.2 deleted `bbq_install_accessibility_workaround()` in a bulk
edit and nothing noticed. Re-run deliberately, with the call removed
again:

    make        rc=0
    make test   rc=0, 198 passing
    every existing gate   green

**No test can catch it**, and that is not a gap in the suite. The
function stays correct and what is gone is its only caller, which is
`evidence.md`'s "a correct function is not a working feature" in the
form where there is nothing left to assert against.

`tool/setup_calls.py` names the calls whose absence is invisible, how
many sites must have them, and the measured reason each is there. With
the call removed it says so and gives the reason:

    src/main.cpp: bbq_install_accessibility_workaround is called 0
    time(s), expected at least 1
    setup-calls:   Qt Widgets aborts on Android whenever a secondary
    window opens while an accessibility service is running (sec 10.7)

### 16.72.1 Two entries, and why not more

**This is not a list of everything `main` does.** It is the list of
things whose loss is silent, which is a much shorter one -- most setup
failures announce themselves by the program not working.

- `bbq_install_accessibility_workaround`, one site. The abort it
  prevents happens on Android, with an accessibility service running,
  which is nobody's development machine and everybody's phone.
- `bbq_ensure_tls_backend`, **two** sites. The backend does not load
  itself on Android and every provider is HTTPS. Two is the point: the
  service entry is the half nobody runs by hand, so losing that one
  alone would surface as a timer that quietly fetches nothing.

Adding an entry is a decision rather than a sweep. A gate that grew to
cover every call in `main` would be a second copy of `main`, and the
first false finding would earn it an ignore list, which is how a gate
gets switched off by instalments.


## 16.73 What the suite never runs, measured

gcov over the whole suite, built into a scratch directory so the tree
was untouched. Thirteen binaries, 210 coverage files, best-case line
coverage per source file:

    src/ui/locator.cpp          55 lines     1.8%
    src/wu/feed.cpp            440 lines    41.8%
    src/wu/client.cpp          132 lines    49.2%
    src/met/nowcast.cpp         75 lines    57.3%
    src/wu/reader.cpp          220 lines    57.7%
    src/openmeteo/forecast.cpp  76 lines    57.9%
    src/graph/forecast_graph.cpp 897 lines  74.9%
    src/store/history.cpp      554 lines    75.6%
    src/ui/main_window.cpp     524 lines    79.4%

**A percentage is not a verdict**, and this project has its own evidence
for that: sec 16.67 and sec 16.68 both found covered code whose test
could not discriminate the value it asserted. What the numbers are good
for is the other direction -- naming what is never run at all.

`src/ui/locator.cpp` is that: 1.8%, a recent feature, and the file whose
header makes the sharpest promise in the tree.

### 16.73.1 A promise nothing checked

> Answers exactly once with `located` or `unavailable`, whichever comes
> first, and never both -- a caller that has to guard against being told
> twice is a caller that will eventually forget to.

`m_answered` keeps that within one request. Across two it did not:
`locate_once` clears the flag and the previous call's deadline is still
outstanding, so it would fire into the NEW request and answer it "no
position within the time allowed" before that request had had its own
time. One call site exists today -- once, at startup -- so it is a
hazard rather than a fault, and the promise is not one to keep only
while nobody asks twice. A generation counter now says which request a
deadline belongs to.

### 16.73.2 The test's limit, found by sabotage rather than claimed

`a_fix_is_answered_exactly_once` asserts the count, and **deleting the
answered-once guard leaves it green.** This machine has the positioning
plugins, so a source is made, nothing produces a fix in fifty
milliseconds, and the deadline is the only thing that ever answers --
one answer with the guard or without it.

Discriminating it needs two things answering the same request, which
needs a source that fails fast; a test conditioned on geoclue's mood
would report the environment rather than the code. **So the count is
tested and the guard is argued**, and the test says so, because a test
whose limits are unwritten gets quoted for guarantees it never made.

### 16.73.3 Two things this cost, both mine

An edit anchored on `if (fresh) {` re-indented from the wrong one of
two identical anchors and corrupted the function -- `evidence.md`'s
rule that an anchor unique when written stops being unique, met while
adding a second copy of the same line. Reverted and redone.

And a `make style` checked with `| head -3` reported rc=0 from `head`
while make had exited 2. The rule against reducing a check's output
before knowing it passed, broken in the act of checking a gate.


### 16.73.4 Per function, which is the useful half of the measurement

The percentages named a file. Asking gcov which FUNCTIONS never execute
named 233 of this project's own, and reading them is what turns a number
into work.

**Most are not gaps.** Sorted by why:

- **Network paths** -- every `fetch_*`, and the `ready`/`failed`
  signals of all three clients. The suite is offline on purpose; the CI
  job is called "build and offline suites" for the same reason.
- **Android-only code.** `bbq_write_widget_picture` reads 0% because
  its whole body is inside `#ifdef Q_OS_ANDROID` and compiles to
  nothing here. That is platform gating, not an untested function, and
  a coverage report cannot tell the difference on its own.
- **GUI lifecycle** -- `toggle_visibility`, `is_available`, the window
  constructor's lambdas.
- **Settings accessors**, which write a real `QSettings` file that
  tests are right not to touch.

**And the data was already stale when it was read**: every `bbq_locator`
function appears in the never-run list, and sec 16.73's own test now
runs them. A coverage snapshot is a measurement of a moment, like every
other measurement of a tree somebody is working in.

### 16.73.5 One real gap, and it was a day old

`bbq_history_default_path()` -- added earlier the same day for the
seeding guard, and executed by nothing. Every test opens an explicit
path, so the branch deriving the default is reached only by the running
program.

It decides where a person's measurements go, and the guard that refuses
to write invented statistics compares against it: a wrong answer there
protects the wrong file. The hazard is a data location that comes back
EMPTY, since the derivation is a directory plus `/history.sqlite` --
so an empty one aims the archive at the filesystem root.

Sabotaged exactly that way:

    'directory != QStringLiteral("/") && directory.length() > 1'
    returned FALSE. (the archive would sit in / -- an empty data
    location derives the filesystem root)


## 16.74 Two correct guards that nothing protected

The three parsers all discard a band on one unreadable timestamp, and
all three say why in a comment: a series short by an arbitrary sample
from its middle draws a gap that means nothing. **Only the WU readers
had a test for it**, written after a null became a sample at the epoch
(sec 12.13).

met.no's guard and Open-Meteo's were correct and unprotected -- which is
the shape that let a call disappear from `main` this same day with the
build and every test still green (sec 16.71.2). A guard nothing asserts
is a guard the next refactor can delete for free.

### 16.74.1 One bad stamp among good ones

The fixture matters more than the assertion. A wholly broken document
would be rejected by a parser that rejects everything, so the test would
pass against code that had lost the property entirely. Each document
here has **one good timestamp and one bad**, which is the case the guard
exists for -- and a control with both good asserts the band is NOT empty,
so the two assertions cannot both be satisfied by a parser that refuses
its input.

### 16.74.2 Sabotaged one at a time, because QVERIFY2 aborts

Removing both guards at once proved only the first assertion: the
function stops at the first failure, so Open-Meteo's half never ran.
Sabotaged separately, each speaks:

    'bbq_met_read_nowcast(met).is_empty()' returned FALSE. (met.no kept
    a band whose second timestamp is unreadable, so the series is short
    by a sample nobody can see)

    'bbq_openmeteo_read(open).is_empty()' returned FALSE. (Open-Meteo
    kept a band whose second timestamp is unreadable)

Sec 16.63.3's lesson arriving a second time in one day: **a test with
two assertions has one witness per sabotage run**, and proving both
means breaking them one at a time.


## 16.75 The archive now says which shape it has

Sec 12 keeps observations **forever** and sizes the file for a decade.
The schema is created with `CREATE TABLE IF NOT EXISTS`, which is a
no-op against a file that already has the tables -- so the day a column
is added, an existing archive silently does not get it and every query
naming it fails. There was no version stamp and no way to tell an old
file from a new one.

**A version nobody stamped cannot be recovered afterwards by any amount
of care later**, which is why this is the half that could not wait. The
migration itself can be written whenever it is needed; the identifier it
will read has to have been there all along.

    PRAGMA user_version = 1

### 16.75.1 What this deliberately does not decide

**Nothing about what to DO when the versions differ.** Migrate in place,
refuse to open, copy aside and rebuild -- those are real choices with
different costs, and picking one while adding a stamp would be deciding
a policy in passing. Recorded as open.

Zero is defined as "written before the stamp existed" and is adopted as
version 1 on open rather than refused, which is honest: the schema has
not changed since, so those files really are version 1.

### 16.75.2 Verified on the real archive, not only a fixture

The test builds an archive, reopens it, and then deliberately clears the
stamp with a raw `PRAGMA` to make the pre-stamp case -- because a
simulated old file is the only kind a fixture can make. The live archive
was the genuine article:

    before: user_version=0  observation rows=2771
    after:  user_version=1  observation rows=2771
    PRAGMA integrity_check: ok

Adopted, with nothing else touched. Sabotaged by never writing the
stamp, the test fails.


## 16.76 What a decade of weather actually weighs

Sec 12.1 sized the archive from a row count and an estimate. Re-derived
by making one:

    empty archive, schema only                53,248 bytes
    plus 105,000 observations, one year     9,412,608 bytes

**About 90 bytes a row**, index included, so 9.0 MB a year and roughly
90 MB a decade. The document said "a few megabytes" for the year, which
is out by two or three times.

The method, since a number without one has a shelf life: create an
archive with `--history-path`, insert 105,000 rows with a recursive CTE
at a five-minute stride, and read the file size. It takes seconds and it
is the only way that sentence stops being an estimate.

### 16.76.1 The churn does not accumulate, checked rather than assumed

The pending queue is written and deleted every round for ever, and
SQLite does not return freed pages to the filesystem without
`auto_vacuum` or an explicit `VACUUM`. So the question is whether a
decade of churn leaves a file mostly holes.

Measured on the live archive:

    page_size 4096, page_count 267, freelist 14 pages, auto_vacuum 0

**Five per cent free, and reused.** The file holds its high-water mark
rather than growing, and the mark is set by the observations -- which
grow monotonically anyway and are the thing being kept. Nothing to fix,
and worth knowing it was looked at.


## 16.77 Four section numbers that resolved to two places each

Reported from claude-guidelines, whose session found it after picking a
section number three times in one afternoon and having it taken from
under them between reading the file and writing it. That is a race whose
losing side is silent, so they went looking for whether it had already
happened unnoticed: six times across three trees, four of them here.

    ### 10.3   3142 Three things a look found, that reading did not
    ### 10.3   3157 Light, dark, or the device's answer
    ### 10.6   3286 A slider crashes the program on Android
    ### 10.6   3353 The mobile layout gives the plot too little
    ## 16.     6154 Three gates that can report success having checked nothing
    ## 16.     6996 The home-screen widget
    ## 17.     6206 Two messages that name a cause the code never tested
    ## 17.     7870 The Android background fetch

**`sec 10.6` was the live one.** Twelve citations, split by meaning: four
mean the accessibility crash and eight the layout. A reader following any
of them landed on one of two sections, and which one decided what they
thought it said.

### 16.77.1 Which one moves is decided by what cites it

The peer's warning, from fuzznet doing the same repair: pick by
citation, not by position. Their uncited duplicate looked obviously
misplaced and their cited one looked like it belonged, so a reader
trusting appearance would have broken five citations to fix a look.

Checked here rather than assumed, and position and citation happened to
agree -- which is only knowable after asking:

- **The later `## 16.` owns the series.** `16.1` to `16.13` are widget
  topics -- "It draws a picture the application rendered", "A stale
  picture must not look current" -- and `widget_picture.h` cites it.
- **The early one is cited once**, by sec 16.39's prose: "sec 16's first
  item, reported in 2026-09-03". Its first item is the `fetch_once`
  finding that sec 16.39 goes on to fix. It moved to **18**, and that
  citation with it.
- **The early `## 17.` is cited by nothing**; `17.1` to `17.4` are the
  Android fetch's, and `main.cpp`'s service entry cites the later one.
  It moved to **19**.
- **Section 10 cascades**, because both duplicates are ADJACENT pairs
  where the second should simply have been the next number. Trailing
  numbers would have left a section numbered after its neighbours.

### 16.77.2 The proof, which is not that the diff looked right

Thirty-three citations moved across eleven files. The invariant is not
"the numbers changed" but **every citation resolves to the same TEXT it
did before**, so the check resolves each one against the headings
afterwards and prints what it lands on:

    sec 10.4  -> Light, dark, or the device's answer          8 cites
    sec 10.7  -> A slider crashes the program on Android      4 cites
    sec 10.8  -> The mobile layout gives the plot too little  8 cites
    sec 18    -> Three gates that can report success ...       1 cite

The diff is **38 insertions against 38 deletions**: a substitution with
no line added or removed, which is the shape a renumber should have and
would not have if a heading had been dropped.

Placeholders in between, because renaming 10.5 to 10.6 while a 10.6
still exists is how a mechanical edit eats its own output.

### 16.77.3 The number is unambiguous now, and the parent still misleads

Found while establishing who owned the `16.N` series, and NOT acted on.
Those sections use two heading levels:

    ## 16.NN    66 sections
    ### 16.NN  142 sections

`16.1` to `16.13` are `###` and are genuinely the widget's children --
"It draws a picture the application rendered". From `16.14` they are
`##`, siblings of `## 16.` rather than children of it, and the topics
left the widget behind long ago: `16.30` is about dashed window edges,
`16.63` about two observed checks being swapped.

So a reader following `16.30` back to a parent now finds one section
rather than two, which is what the renumber fixed -- and that parent is
"The home-screen widget", which has nothing to do with it. **The
ambiguity is gone; the wrong answer is still there.**

Not fixed here, and the reason is the same one that decided which
duplicate to move: `16.N` is cited by number throughout this file and
from source comments, so renaming the series is a change to hundreds of
references to improve an appearance. It is recorded for whoever decides
how this document is shaped, which is not a call to make while repairing
something else.


## 16.78 A store that failed to open still called itself open

Found by damaging an archive on purpose, which is a thing this program
has to survive: it keeps observations for a decade in one SQLite file,
and power cuts and full disks are ordinary.

Both damaged cases are handled by the diagnostics -- `--history` against
a file of rubbish says "cannot open: file is not a database", and
against a truncated archive "database disk image is malformed", each
exiting 1. The applet survives too: it drew, fetched, and said `record:
none yet`.

**What it said on the status line was wrong.**

    last error: observed: the store took 0 of 288 observations:
                Parameter count mismatch

The archive was not a database. "Parameter count mismatch" is a prepared
statement complaining about a bind, two layers downstream of the real
answer -- and it is `sec 19`'s shape exactly: a message naming a cause
the code never tested.

### 16.78.1 SQLite opens lazily, and the flag did not wait

    if (!database.open()) { return false; }
    m_open = true;
    ...
    if (!create_schema()) { return false; }   <- m_open stays true

A file that is not a database **passes** `QSqlDatabase::open()`, because
nothing has read it yet. It fails at the first statement, which is the
schema. By then `m_open` was true, so `open()` returned false while the
object went on calling itself open -- and all **nineteen** `if
(!m_open)` guards downstream let calls through to a database that had
refused to exist.

One line: `m_open = false` before that return. The status line then
carries a real condition instead of an invented one.

### 16.78.2 What is still not right, and is not this fix

With the wrong message gone, **nothing durable says the archive failed
at all.** The open error is written to `m_last_error` at startup and the
first band message replaces it seconds later, so a reader with a corrupt
archive sees an ordinary status line and a program that quietly does not
remember. `record: none yet` is consistent with it and equally
consistent with a fresh install.

Sec 12 says a store failure "is reported and not fatal". It is reported
once, into a field whose whole job is to hold the LATEST thing, and a
store that never opened is a standing condition rather than an event.
Recorded rather than fixed: making it stick is a change to what the
status line is for, and that is a design question about the one line
this program has to say things in.


## 16.79 The history endpoint fell thirteen hours behind the current one

*It had not: the answer was a cached one (sec 2.6.5.2).*

Measured 2026-09-07 around 21:00Z, on three stations fetched within a
minute of each other:

    ISTOCK877   observed history ends 07:24Z   current 20:48Z
    IENSKE4     observed history ends 07:29Z   current 20:49Z
    IJOHAN69    observed history ends 07:25Z   current 20:49Z

**The stations are reporting.** `current` answers with a reading minutes
old for every one of them. Weather Underground's history endpoint is
about thirteen and a half hours behind its own current endpoint, across
stations, so it is the provider rather than any station.

The visible symptom is this program calling a live station quiet:

    observed   FAIL  ISTOCK877 has not reported for 13 h 28 min

Which is TRUE of the endpoint that was asked. Sec 12.13.3 measures
staleness from the newest observation the observed band returned, and
that is the right source for the question "is the archive advancing" --
it just reads as an accusation against the station.

### 16.79.1 The design already answers it, and the comment that says so
### was resting on this

`current` is deliberately not archived. The comment gives the reason --
an instantaneous reading has no honest duration, and storing it with one
would put a priority-300 band across minutes nobody measured -- and then
says: **"Nothing is lost: the station's own history reports the same
reading on the next observed fetch, with an honest duration."**

That is a claim about somebody else's system, and today it is thirteen
hours from being true. What saves it is a property nobody wrote down as
a defence: **the observed fetch asks for a whole DAY, not for what has
arrived since**, and `record_observations` is INSERT OR IGNORE on
`(station, valid_utc)`. So when the endpoint catches up, the next fetch
of that day returns the missing hours and they land, harmlessly, beside
what is already there. The backfill covers the case where the lag
outlives the day.

**The condition is that a fetch happens after the catch-up**, and
nothing on this machine guarantees one: the timer is not installed
(sec 16.64), so the archive advances only while somebody has the applet
open. A provider lag and an absent timer are separately harmless and
together are how a day goes missing.

### 16.79.2 That property is asserted now, and the first sabotage proved
### nothing

It had never been tested. `observations_survive_being_stored_twice`
covers the SAME series arriving twice, which is idempotence; a catch-up
is a SUPERSET arriving later, and nothing asserted what happens then.

**The first sabotage was behaviourally equivalent and the suite was
right to stay green.** Skipping rows older than the newest one held
still reaches 288, because a day that stops at 07:24 and returns
complete is an EXTENSION -- the skipped rows are exactly the ones
already stored. It modelled the WU case and not a defect.

The defect that property actually guards is an "we already have this
day" shortcut, which is a plausible thing to add and would leave the
morning's 88 rows as the whole day for ever:

    'store.observation_count(...) == 288' returned FALSE. (the day
    holds 88 rows after a catch-up that should have brought it to 288)

It also fails `a_day_with_a_hole_in_it_is_still_asked_for` in the feed,
which is the same property one layer up -- so the pair of them are what
keeps sec 16.79's "nothing is lost" true.

### 16.79.3 And then it happened, which is better evidence than the test

The endpoint caught up overnight. One fetch, 2026-09-08 08:0xZ:

    before  1567 rows, newest 2026-09-07 07:19:59Z
    after   1864 rows, newest 2026-09-08 08:03:53Z

**297 rows in one fetch**, which is the whole twenty-five hours that had
been missing, arriving because the observed fetch asks for a day rather
than for what has come in since. Checked for holes rather than trusted:
312 intervals since 06:00Z the day before, largest gap 360 s, none over
fifteen minutes. Nothing was lost and nothing was papered over.

Verification felt it the same round -- `nowcast at 1h` went from n=17 to
n=30, `hourly at 2d` from 29 to 41.

**The unit test proves the mechanism; this proves the premise.** The
test can only show that a superset arriving later lands correctly. What
it cannot show is that the provider ever sends one, and that was the
half sec 16.79 had to leave as an assumption about somebody else's
system. It held.

Recorded, not fixed. Archiving `current` would trade a real hole for a
band that lies about its own duration, and that trade is sec 12's to
make rather than a fix to slip in while looking at something else.


## 16.80 A message that stopped at a colon

Seen while the key scrape failed transiently, on the path sec 2.2
already calls the fragile one:

    no API key: Error transferring https://www.wunderground.com/
    forecast - server replied:

Qt's text ends "server replied:" and then whatever the server said,
which for a bare 404 from a CDN is **nothing**. So the reader gets a
sentence that stops at a colon and reads as truncated -- the message
looking broken on top of the thing that actually broke.

The status is the actionable half, and this program names it everywhere
else: `no data (HTTP 204)` from the client, `HTTP 401` from the probe.
It names it here now, and drops the dangling clause when the server
said nothing.

### 16.80.1 The half a test written for the 404 would have let rot

A transfer that never reaches a server has **no** status, and there
Qt's text is the whole of what is known and must come back untouched.
That is the case a test aimed at the 404 would never look at, so it is
asserted explicitly -- and it is the one the sabotage broke:

    if (false) { /* a statusless failure gets the suffix too */

    Compared values are not the same

Out of the reply handler as a free function, because a message is worth
testing and staging a network failure to test one is not.


## 16.81 A clock that moved backwards stalled every band

Freshness is `now - last >= interval`, and the subtraction alone
stalls. A stamp AHEAD of the clock makes it negative, so the band is
never due until the clock catches up past it -- hours, if the jump was
hours.

Not a contrived case on the platform this runs on. **Android restores
the RTC at boot and the network corrects it afterwards**, so a stamp
written between the two is ahead of the clock that follows it. The
applet would sit refreshing nothing, with a staleness line measuring
from a moment that has not happened.

A stamp we cannot have written yet says the clock moved, not that the
band is fresh, so the honest answer to "is it due" is yes.

The test asks `due` -- what the scheduler actually calls -- and pins the
case that must NOT change with it: a band fetched five seconds ago stays
not due, or nothing throttles the provider. Sabotaged, the guard's own
case is what fails:

    'feed.due(bbq_wu_product::observed, now)' returned FALSE. (a stamp
    an hour in the future reads as a recent fetch, so the band stalls
    until the clock catches up to it)

Found by reading `feed.cpp`, which sec 16.73 measured at 41.8% executed
-- the largest file in the tree the suite runs least of.

### 16.81.2 The rest of that class, swept, and two more found

Eleven places subtract from "now". Most cannot care: a view's left edge,
a drawn x-coordinate, a label. Two could, and both were wrong in the way
the band was.

**Discovery skipped itself.** `ran != 0 && now - ran < stale` is the
same sentence as `overdue` with the future case missing, so a stamp
ahead of the clock stopped stations being discovered until the clock
caught up. It asks `overdue` now -- whose own comment says it exists so
that "the one thing they all have to agree about is written once". This
is what not using it costs, in the same file, a few hundred lines down.

**The tray called old data fresh, which is the worse polarity.** The
band stall merely stopped working; this reassures -- on the surface its
own test calls "the likelier place for a stale number to be believed",
because it is glanced at rather than read. `(now - oldest) > threshold`
is false for a negative difference, so a clock that moved back under a
stored stamp made two-hour-old data read as current.

    'tray.toolTip().contains("STALE")' returned FALSE. (a stamp three
    hours in the future reads as fresh)

The others are benign and were checked rather than assumed: the
staleness warning and the expiry cutoff both fail SAFE under a backwards
jump -- no false alarm, nothing deleted early -- and
`bbq_describe_duration` already answers "no time at all" for a negative
span, deliberately.

### 16.81.3 And the fix left the tooltip arguing with itself

Teaching the tray to say STALE was half of it. The age beside it comes
from the same subtraction, and `bbq_describe_duration` answers "no time
at all" for a negative span -- deliberately, because "-3 min" about how
long something has been quiet is worse than the vaguer true thing.

**Correct in isolation, and in this sentence it reads as freshly
fetched:**

    Oldest band no time at all old   STALE

A reader glancing at that learns nothing except that the program is
confused. The clock is the thing that is wrong, so it says so now --
"Oldest band is stamped ahead of the clock" -- and the test asserts
both halves, because the flag being right while the sentence contradicts
it is exactly what one assertion would have missed.

**A fix that produces a self-contradicting message is not finished**,
and the way to notice is to read the whole surface it lands on rather
than the field that was changed.

### 16.81.1 The commit before this one claimed the record it did not make

Its message says "Also records the sweep of the class sec 16.63
opened". It did not: the script that was to write both sections aborted
on a mismatched anchor and wrote nothing, while the code and the test
were staged by name and committed anyway.

**A commit message is a claim like any other**, and that one was false
for as long as it took to notice. Recorded here rather than by
rewriting it, because the history is pushed and another session is
working in this tree -- amending under them is worse than a message
that has to be read with its successor.


## 16.82 The verdict is measurably pessimistic, and the archive says so

The archive was built to score forecasts. It now has enough to score
**this program's own answer**, which is stored as the `grill` quantity,
and every bucket points the same way:

    band4 bucket8  n=87  bias -0.107  MAE 0.173
    band6 bucket8  n=87  bias -0.063  MAE 0.110
    band3 bucket2  n=50  bias -0.088  MAE 0.126
    band3 bucket1  n=46  bias -0.076  MAE 0.095
    band6 bucket6  n=53  bias -0.057  MAE 0.063
    band4 bucket6  n=53  bias -0.011  MAE 0.054

**Six of six negative** on this archive. A negative bias means the
verdict rates an afternoon WORSE than it turned out, and the score runs
0 to 1 with `good_enough` at 0.5, so -0.107 would be a fifth of the
threshold the recommendation turns on.

> **THIS DID NOT REPLICATE, and the claim above is withdrawn. See sec
> 16.87.** A second archive, on the phone, for the same station and the
> same band and bucket, reads near zero on four times the samples. What
> is written here is what one archive said; what it is EVIDENCE of is
> nothing yet.

### 16.82.1 Where it comes from is measured too

Wind, over-forecast at this station by every provider:

    wind_kph band6 bucket8  n=87  bias +8.63  MAE 8.72
    wind_kph band4 bucket5  n=41  bias +8.21  MAE 8.21
    wind_kph band6 bucket5  n=41  bias +6.76  MAE 6.76

**`bias` equals `MAE` in three of those**, which means every single
error ran the same direction -- 41 and 87 samples without one exception.
That is a systematic offset, not noise, and the shape expected of a
sheltered garden station measured against a model for open terrain.

`bbq_grill_weather_score` multiplies by `ramp_down(wind, ...)`, so wind
forecast too high pushes the verdict down. The two measurements agree
about direction and about which leads are worst.

**And the threshold is where it bites.** The ramp is fine at 15 km/h and
ruins at 45, so it spans 30 and an 8 km/h offset costs 0.27 of that
factor -- but only for hours whose wind lands INSIDE the ramp. Measured
over 1864 observations at this station:

    true wind averages 5.0 km/h, and never exceeded 21.0
     2.0% of hours have a true wind above 15
    39.3% of hours have a forecast wind above 15, once its +8.2 is added

**The wind at this station almost never matters, and the forecast says
it matters on two hours in five.** That is the whole mechanism: a factor
that should sit at 1.0 is pulled below it on about 37% of hours, which
is the right order to produce the -0.011 to -0.107 measured on the
verdict itself.

### 16.82.3 Rain is a second source, and the archive cannot say how often

The rain term is `ramp_down(rain, 0.0, rain_ruins_mm_h)` -- **zero, not
a threshold**, so ANY forecast rain costs something, linearly to nothing
at 2 mm/h. Rain is over-forecast here too:

    precip_rate band5 bucket5  n=12  bias +0.375
    precip_rate band5 bucket4  n=24  bias +0.327
    precip_rate band3 bucket1  n=36  bias +0.275

and 99.1% of observed hours had no rain at all. So the same shape as
wind: a factor that should sit at 1.0, pulled below it by a forecast of
weather that did not arrive.

**What cannot be said is how often**, and the reason is the archive's
own design. Sec 12.1 keeps sums and counts rather than the samples they
came from -- "a fixed size" is the whole point -- so a mean error of
+0.375 over twelve comparisons is equally one hour wrong by 4.5 and
twelve wrong by 0.375, and nothing stored distinguishes them.

The wind answer was only available because the threshold is 15 km/h and
the offset is near-constant, so observations plus a constant reproduce
the forecast distribution. Rain has no such threshold and no such
constancy.

**A worthwhile limit to know rather than a fault**: the archive answers
"how wrong, on average" for everything and "how often it mattered" only
where a threshold and a steady offset let the distribution be
reconstructed.

### 16.82.4 All three inputs push the same way, and they multiply

Temperature is the third, and it reaches the verdict most reliably of
the lot. The ramp is `ramp_up(temp, 5, 25)`, and at this station:

    temperature band4 bucket8  n=87  bias -1.53
    temperature band6 bucket8  n=87  bias -0.91
    temperature band6 bucket6  n=53  bias -0.85

    observed range 8.0 to 24.0 C, mean 15.0
    100% of hours inside the 5-25 ramp, none saturated at either end

**Forecast too cold, on a ramp nothing ever escapes.** A 1.53 C shortfall
is 0.077 of a factor that applies to every single hour -- where wind
applies to 37% of them and rain to an unknown share.

`bbq_grill_weather_score` MULTIPLIES the three, so the errors compound
rather than average out. At 15 C the true temperature factor is 0.5 and
a forecast 1.53 colder gives 0.425 -- the factor is 85% of what it
should be, before wind takes its turn on two hours in five.

**Three independent quantities, three providers, one direction.** That
is what makes it a station property rather than a provider's fault: a
sheltered garden thermometer reads warmer than the model, a sheltered
anemometer reads calmer, and both differences push the verdict the same
way.

### 16.82.2 What is NOT decided here

The correction exists and the verdict does not use it. That follows from
sec 12.5, which settled that a correction is drawn as its own band
rather than edited into the data, because "a number nobody reported does
not get to look like one that was".

**That reasoning may not reach the verdict, and this is the holder's to
say.** The verdict is not a provider's number being dressed up -- it is
this program's own opinion, already labelled as such. Feeding it the
program's own best estimate of wind rather than a forecast known to run
eight km/h high would not make anything pretend to be a measurement.

Recorded with the numbers rather than acted on. The archive was built
to answer questions like this one, and it has: the answer is that the
recommendation is biased toward saying no.


## 16.83 The suite under ASan and UBSan

Run once the machine was quiet enough to do it politely -- niced,
single-threaded, so one core rather than twelve while another session
waited on load for a measurement of its own.

**Thirteen binaries, all exit 0. No memory error and no undefined
behaviour anywhere.** For a Qt program of this size that is the result
worth having, and it is the first time anybody has asked.

Two leak reports, under 500 bytes between them:

    256 bytes, 16 allocations   QScroller::grabGesture, inside Qt
    240 bytes,  8 allocations   bbq_accessible_without_value, ours

The first is Qt registering a gesture recogniser that lives as long as
the process. Not a defect and not ours.

### 16.83.1 The second was the test, and `delete` was the wrong fix

`a_slider_reports_no_value_to_accessibility` asks the factory for two
interfaces and registered neither. In the running program Qt's
accessibility cache owns whatever a factory returns; here they were
nobody's.

The obvious repair does not compile: **`~QAccessibleInterface` is
protected**, which is Qt saying the cache destroys these and a caller
does not. So the fix is not to delete them but to hand them to their
owner --
`QAccessible::deleteAccessibleInterface(registerAccessibleInterface(x))`
-- which is the door they would go through in the application.

A compiler error that names the ownership rule is a better answer than
a leak-free test that had guessed.

Confirmed by rebuilding and re-running that binary alone: no report
file at all, where there had been one.

### 16.83.2 What that did not cover, and then did

The sanitized binaries were the OFFLINE suite, so nothing in them
exercised a live fetch or the render. The application was built the same
way afterwards and run on both.

**A live fetch** -- network, TLS, JSON parsing, the SQLite store, into a
scratch archive so the real one was untouched. Clean, exit 0, 409
samples stored.

**A full render** -- widgets, painting, the composite, the graph at a
three-day view. Clean, and its PNG is the same size as the plain build's
to within a few hundred bytes of PNG compression.

The only leak in either is Qt's own, the same `QScroller::grabGesture`
the suite showed: **16 bytes, one allocation**, a gesture recogniser
registered for the life of the process.

That leak is also why the render "failed": ASan exits non-zero when it
reports one. Checked rather than assumed -- with `detect_leaks=0` the
same command exits 0, and so does the unsanitized build. **An exit code
whose cause is inferred is a fact about the inference**, and the two
runs cost thirty seconds.

**Still not covered**: the Android paths, which need a device, and the
GUI event loop beyond what a shot drives.


## 16.84 The same stale count, fifty lines from the one I fixed

Sec 16.53 removed "six gates" from the README because the Makefile ran
eight, and said why: a count in prose is a fact about the tree that
nothing re-derives. **Fifty lines below it, "every option, not the eight
`--help` lists" was wrong the same way.** `--help` lists ten.

The sweep that morning missed it, and the reason is worth more than the
fix. It matched a number followed by one of a few nouns -- gates,
suites, tests, headers, files -- because those were the counts I was
thinking of. Here the noun is `--help`.

**A detector built from the instance in hand finds that instance's
shape.** Sec 16.46 says the same thing about a count inheriting its
query; this is it happening to the person who wrote that down, in the
same file, on the same day.

Swept properly since -- every number in the README, filtered by hand.
The rest hold: the band cadences and horizons were checked against a
live fetch (sec 16.53), "the other two providers" is right because one
of the three needs a key, and the storage figures are sec 16.76's own
measurements.


## 16.85 The widget's number sits on top of a day name

Looked at on the device rather than reasoned about. The phone was
attached for the first time since these changes, a widget is placed, and
`files/widget.png` is what the home screen is showing:

    the big current temperature, centred at the top
    a day-name plate, drawn at its midnight, in the same strip

They collide. Enlarged, the fragments of "Tue" are legible around and
behind the digits -- **the number is fine and the day name is ruined**,
which is the wrong way round for a label that exists to answer "which
day is this".

It is a positional coincidence rather than a constant fault: the name is
drawn where its midnight falls, the number is centred, and they overlap
only when a day boundary lands near the middle. That is also why it has
not been noticed -- it depends on the hour the picture happens to be
drawn at.

**Settled by the holder 2026-10-25: the name under the reading is
skipped.** Three answers were on the table, and the other two were
rejected:
- moving the number to a corner, which is the placement sec 16.20 tried
  on the device first and rejected, because both corners collided with
  an axis label;
- dropping day names from the widget altogether, which loses every name
  to fix one.

The name loop already skipped a name that would fall off the right
edge, so this is the same shape, and the divider still marks the
boundary. What stood in the way was that the graph did not know where
the reading goes. So it is told: `bbq_widget_reading_box` lays the
reading out once, and both `draw_reading` and
`bbq_pose_graph_for_picture` use that layout. The pose hands the box to
the graph as an area to keep clear, and the graph leaves out a day name
whose plate would cross it. `bbq_borrowed_graph` puts the area back, so
the window's own graph never keeps anything clear.

Tested off the device. Rendered with a band across the top kept clear,
a view with one midnight differs from the control, and only inside that
band, so the name went and nothing else did. The pose test checks the
area is the reading's box at the top centre, and is gone after the
render. Each of the three parts, removed in turn, fails its test. Not
yet seen on a phone.

### 16.85.1 A false finding avoided by not truncating

The first listing of `files/` used `head -6` and showed no `widget.png`,
which would have been a live defect -- a widget placed and nothing drawn
for it. The file is there, 73 kB, written the same minute as the
archive; it is alphabetically last and the truncation cut it off.

Fourth time today that reducing output before reading it produced a
wrong answer, and the first where the wrong answer would have been a bug
report about somebody else's device.

### 16.85.2 The same strip, and the other labels in it

Found 2026-10-25 by asking what else along the top of the plot the day
names did not know about, and then LOOKING: a scratch render of the
phone layout with a midnight placed at the left, at the right and with
wind on.

- **Day names through the axis labels.** On a phone the labels are
  drawn inside the plot (sec 10.5), at the height the names use. A
  midnight in the first few columns put "Mon 14" through "21 C". One in
  the right fifth put it into "10 mm/h" and "100% rain", or under them
  as fragments. The right-edge skip only caught a name that would leave
  the plot. Such a name is now skipped, as the holder chose for the
  reading. The comparison is letters against letters, not plates: a
  name a few pixels right of "21 C" read fine, and the first version
  dropped it.
- **"12 km/h" printed over "10 mm/h", on every layout.** d2a90aa moved
  the rain label to the top, where the wind's already was, so ticking
  Wind left neither readable. Wind has its own row, under the chance's.
- **The phone's wind label was white.** `edge_label` set `axis_text`
  after drawing a plate, overriding the wind colour its caller had set.
  It puts the caller's pen back now. Every caller sets one first; the
  day names have done so since sec 16.90.

Tested by rendering, not on a phone. The test compares each view with
the same view twelve hours later, which keeps the hour ticks in place
and has no midnight. Under a label only the divider's column may
differ, and in open plot the name must appear too, which shows the test
can see one. Turning wind on must change nothing beside the rain and
chance labels, and on a phone what it adds must be the wind's colour.
Each of the three fixes, removed in turn, fails its check. The
right-hand case was proved separately, by running it first, because the
loop stops at its first failure.

### 16.85.3 A parked readout under the scale labels

Found by the same renders, with the cursor parked at a few columns
across the phone layout. The readout box sits at the top of the plot
and the scale labels are drawn after it. So one parked near the right
edge had "10 mm/h", "100% rain" and the wind's maximum printed through
it, and neither the readout nor the scales could be read. A phone's
readout stays parked where the finger left it (sec 16.35), so this was
not a passing glitch.

Drawing the readout on top would have hidden the scales instead. It
moves down, to just below whichever labels it would cross. A readout
in open plot stays at the top, and on the desktop the labels are in the
gutters, so nothing changes there. A side effect, seen in the renders:
the moved box no longer covers the day name beside it.

The test parks the readout near the right edge and requires that
nothing changes where the labels are, apart from the cursor's own line.
That line snaps to the nearest real sample rather than the column asked
for, and the test's first version failed on it, so the line is now
found as whatever differs near the bottom of the plot. With the box
pinned back at the top, 1578 label pixels change and the test fails.


## 16.86 A second archive, and what it says about the correction

The phone keeps its own archive, fetched on its own schedule from its
own network. That makes it a genuinely independent witness rather than
the same measurement read twice, which is the distinction
`evidence.md` opens with -- and it was pulled off the device rather
than assumed.

**Wind, per band, both archives:**

    band                  desktop (n)      phone (n)
    3  nowcast (WU)       +3.69 (146)     +5.72 (633)
    4  extended (O-M)     +6.63 (296)     +7.69 (734)
    6  hourly (WU)        +6.22 (296)     +7.55 (734)
    5  CORRECTED          -0.26 (200)     +0.48 (515)

Two devices agree that every raw band over-forecasts wind by four to
eight km/h, and that **the corrected band does not.** That is the
correction doing exactly what sec 12.5 built it for, measured rather
than argued, on data neither archive shared with the other.

### 16.86.1 And it does not help the other two

    temperature   raw -0.04..+0.53   corrected  +0.12 desktop, -0.88 phone
    precip_rate   raw -0.13..+0.21   corrected  +0.21 desktop, +0.28 phone

**On the phone the corrected temperature is worse than any raw band**,
and rain is slightly worse on both. That is not a fault so much as the
shape of the thing: subtracting a bias measured over tens of samples
helps when the bias dwarfs its own uncertainty, as wind's does, and adds
noise when it does not. `bbq_correction_minimum` of 20 keeps the
correction off the wildest noise; it does not make a 0.3 C estimate
precise.

**Not like-for-like, and the caveat is load-bearing**: the corrected
band has its own sample count and its own span, so these are two
populations compared, not one population before and after.

### 16.86.2 What it means for the decision sec 16.82 leaves open

Feeding the verdict the corrected band would remove the wind error --
the term that reaches 37% of hours and moves the score most -- and would
do nothing reliable for temperature or rain. That is a better-shaped
answer than "correct everything", and it is now measured on two
independent archives rather than reasoned from one.

Still the holder's. But the evidence has stopped being an argument about
what the correction ought to do.


## 16.87 The verdict finding did not replicate, and it was mine

Sec 16.82 said the verdict is measurably pessimistic. **One archive said
that.** The phone keeps its own, fetched independently, and for the same
station -- both verification tables hold ISTOCK877 and nothing else,
checked rather than assumed -- it does not agree:

    band 6 (hourly), verdict bias per lead bucket

    bucket   desktop n / bias      phone n / bias
    0          7  -0.056            30  -0.014
    1         12  -0.063            41  +0.012
    2         13  -0.109            50  -0.015
    3         21  -0.031            68  -0.017
    8         87  -0.063            84  +0.009

Same station, same band, same quantity. The desktop is negative in every
bucket; the phone sits at zero and crosses it twice, on a larger sample
in all but the last row.

**The phone's archive is older and four times the size.** 3769
observations against 1864, and its verification has been accumulating
since long before today. The desktop's was empty this morning -- sec
16.65 records the first row landing -- so what sec 16.82 measured is one
short period, in one place, and the second witness says that period was
not typical.

### 16.87.1 What survives and what does not

**Replicated, strongly:** the wind bias itself. +6.63 desktop against
+7.69 phone on the extended band, +6.22 against +7.55 on hourly, and the
corrected band flat on both (sec 16.86). Two archives, one answer.

**Not established:** that it moves the verdict. The mechanism is real
and the effect on the output is not shown, which are different claims
and I ran them together.

### 16.87.3 And the larger archive says more than "unknown"

Pooling the raw forecast bands rather than reading buckets one at a
time:

    phone    pooled verdict bias  -0.001   over n=1799
    desktop  pooled verdict bias  -0.0525  over n=726

**-0.001 on 1799 comparisons is not "no evidence", it is evidence of no
bias.** The phone's thirty verdict rows split twenty negative to ten
positive, which leans the same way sec 16.82 saw and carries no
magnitude with it: the pooled figure is a thousandth of a score whose
decision threshold is a half.

So the finding is not merely unreplicated, it is contradicted by the
better sample. The desktop's -0.0525 is one short window -- its
verification began this morning -- and the most likely reading is that
the weather in that window came out better than forecast, which is what
a small sample of a variable thing does.

**The wind bias remains real and remains uncorrected in the verdict.**
What is now clear is that it does not show up as a systematic error in
the output, which is a fact about how much slack the ramps have rather
than a reason to stop measuring.

### 16.87.2 The error was structural, not arithmetic

Every number in sec 16.82 is correct. The archive was queried properly,
the invariants held, the thresholds were read out of the source. What
was wrong is that **a single archive was treated as the world** --
`evidence.md`'s first rule, met by the session that had spent the day
citing it.

The tell was available and I did not look for it: the desktop's
verification was hours old and every bucket had n under 90. A
measurement whose whole population arrived this morning is a measurement
of this morning.

**The second archive existed the entire time**, four feet away on a
phone, and was pulled for an unrelated reason -- to see what the widget
was drawing. Corroboration was cheap and I did not go and get it until
something else took me there.


## 16.88 What the render actually costs, measured on a busy machine

Reported from the phone: the view is too slow to drag, on a Fold.

**The phone is running the build from 2026-09-06**, which predates sec
16.57's grill-window cache. That cache took a scan out of `paintEvent`
that runs once per frame and costs about half a millisecond per day of
composite span.

Measured properly, at a sixteen-day view on 900 pixels:

    with the cache     12.6 ms per paint
    without it         22.2 ms per paint

**9.7 ms a frame, 43% of the cost**, and the phone pays it on every
drag.

### 16.88.1 The minimum, not the mean, because the machine is shared

The first attempt reported 14.1 ms and then 28.3 ms for the SAME
configuration an hour apart -- load moved from 6.8 to 14 between them,
and a mean of that measures the other sessions.

The figures above are the fastest of twelve batches of ten. The fastest
batch is the least interrupted one, so it is the honest floor for the
code rather than a description of the afternoon.

**A timing taken once on a shared box is a claim about the box.**

### 16.88.2 What is left, and what is not yet known

*Settled by sec 16.89, which measured it. Both candidates named here
were wrong: `reduce()`'s binary searches are 0.8% of the paint, and
antialiasing was a third of it before the real faults were fixed and is
a tenth after. The answer was neither -- it was the SHAPE of four fills.
The width scaling recorded above is real and is explained there.*

Within a single run the cost scales roughly with plot WIDTH -- 16.6,
28.3 and 39.0 ms at 400, 900 and 1600 pixels -- so what remains is
per-column work and rasterisation, not anything that scales with the
span. A Fold's screen is wide, which is the wrong direction for it.

`reduce()` runs once per column and asks the composite for an owner and
a range, so a paint does something like a dozen binary searches per
column where a single forward cursor would do. **That is a candidate and
not a diagnosis**: the alternative explanation is Qt's raster engine
filling antialiased paths, and nothing here separates them yet.
Measuring which before changing either.

## 16.89 Narrow and translucent is the expensive shape

The paint is **7.0x faster at the default view** and 2.7x faster at the
widest, and every part of the win came from changing the SHAPE handed to
the rasteriser rather than from drawing less.

Measured back to back against a worktree at the pre-change commit, three
rounds, on the same loaded machine:

    view      before      after     speedup
    1 day     72.8-81.8   10.5-10.9   7.0x
    3 day     62.3-73.4   13.3-14.0   4.8x
    16 day    74.8-85.4   27.7-29.2   2.7x

### 16.89.1 The fixture was measuring the wrong program

The first day of this went into attributing a 30 ms paint. The number
was real and the program it described was not the one on the phone:
`grillable_days` sets `precip_rate`, `precip_chance` and `wind_kph` to
**zero for every sample**, so the rain path enclosed no pixels, the
chance wash drew nothing and the wind block cost 1 microsecond.

Three of the seven drawing layers were inert, and they were three of the
four expensive ones. On a fixture carrying rain, chance and wind the
same commit costs **60 to 85 ms**, not 30.

The tell was available and was read past: the section timed as "rain"
cost 4.4 ms while its path had a bounding box **zero pixels tall**. A
layer that draws nothing cannot cost a sixth of the paint, and asking
how it could turned the investigation around.

It could because **the mark spanned more than its name**. Between the
rain fill and the next mark sat the wind block and the sample-dot loop,
so three layers were being reported as one. Split, rain is 76 us, wind
is 1 us and the dots are the rest. **A timing label is a claim about
where a mark was put**, and the first version of the comment in
`forecast_graph.cpp` believed the label and blamed QPainterPath for a
cost that was never its.

**A fixture built to exercise one thing is silent about the rest, and
its silence reads as a measurement.** The grilling-window fixture was
written to test window scoring, where rain and wind are exactly what you
leave out.

### 16.89.2 The mechanism, measured rather than reasoned about

Qt's raster engine blends a *wide* rectangle at about 2 ns per pixel and
a *narrow tall* one at about 18. Same total area, same colour, same
device: only the shape differs.

    17 strips 24x556, translucent    18.0 ns/px   4074 us
    same area, one wide rect          2.0 ns/px    470 us
    17 strips, OPAQUE                 1.3 ns/px    300 us
    17 wide short bands, translucent  1.3 ns/px    300 us

**Narrow and translucent together are the expensive case; either alone
is fine.** A short span amortises none of the blend's per-span setup,
while an opaque fill is a memory fill with almost none to amortise.

Batching does not rescue it. The same seventeen strips as one
QPainterPath cost 21.3 ns/px and as one `drawRects` call 16.3 -- both
worse than seventeen separate `fillRect`s.

### 16.89.3 The four fills, and what each was worth

Each is the same defect in a different layer: something drawn per column
or per window that is really one wide shape.

- **The grilling-window shade**, 4.4 ms of a 17.8 ms paint. Seventeen
  translucent strips over the plot. Nothing is under them but the
  background fill -- the only earlier draw returns first, on an empty
  composite -- so where the background is opaque the blend has one
  possible answer. Computed once per window with `bbq_flatten_over` and
  filled opaque: **4391 -> 787 us**.
- **The chance wash**, one `drawRect` a single pixel wide per column.
  Adjacent covered columns are contiguous, so it is really a skyline
  with a stepped top edge. Drawn as one polygon per covered run:
  **2218 -> 248 us**.
- **The provenance ribbon**, a `setPen` and a stroked line per column --
  nine hundred pen changes a frame, each of which discards the stroker's
  state. It is a run-length encoding by construction; drawn as the few
  filled rectangles it really is: **2301 -> 1100 us**.
- **The window edges**, two `Qt::DashLine` rules per window, which the
  dash generator turns into forty-odd polygons each. Filled directly as
  the upright rectangles they are, reproducing Qt's own {4, 2} pattern
  at flat caps: **13467 -> 5760 us** for the block.

### 16.89.4 What was not the problem

Recorded because each was checked and each looked plausible:

- **`reduce()`'s per-column binary searches**, sec 16.88.2's candidate
  and this pass's first suspect: **76 to 225 us, under 1% of the
  paint.**
- **Antialiasing.** A third of the paint before the fills were fixed
  (26.5 ms against 17.7), which is why it looked like the answer -- and
  a tenth afterwards, because what it was expensive ON was the dashed
  rules and the per-column strokes. It stays on. Turning it off is worth
  about 10% and would make every thin rule crisp and full-strength
  instead of soft and half-strength, which is a decision about how the
  program looks and not one a speed pass makes in passing.
- **The paint device's format.** ARGB32 premultiplied, plain ARGB32,
  RGB32 and the QPixmap that `grab()` renders into all blend within
  10% of each other, so the fixture was not on a slow path.
- **Rectangle alignment.** Rounding the shade to integer pixels changed
  4361 us to 4325.

### 16.89.5 Measuring at all, on a machine somebody else is using

Wall clock was unusable: identical configurations measured 12.6 ms and
40.8 ms as load swung between 6.8 and 48.7. Three things made the
numbers mean something, and the third is the one that mattered.

`clock_gettime(CLOCK_PROCESS_CPUTIME_ID)` rather than elapsed time, so
another session's build is not in the figure. The minimum of fifteen
batches of ten rather than the mean, per sec 16.88.1. And **both arms
measured in the same process, alternating**, because CPU time still
drifts with cache pressure and clock speed -- the same code measured
12.9 ms and 8.5 ms an hour apart in this pass.

**Only ratios within one run survive that, so every figure above is
paired with the thing it is being compared against.**

### 16.89.6 Proving the picture did not change

A speed change that alters the drawing is a different change. The proof
is a worktree at the pre-change commit with the same shot-dumping test
patched into both trees, rendering six images -- dark and light, at one,
three and sixteen days -- and comparing them pixel by pixel.

Two differences survive, and both are wanted:

- **The day names**, which is sec 16.90 and a fault this pass found
  rather than caused.
- **The ribbon**, about 5400 pixels of a 7-pixel strip. It was stroked
  with a one-pixel pen at integer coordinates with antialiasing on,
  which spreads every column across two at partial coverage and blurs
  neighbouring band colours into each other. It is now the exact colour
  per column. Visually the two are indistinguishable at 3x.

Everything else is identical.

`bbq_flatten_over` gets its own proof, because substituting an opaque
fill for a translucent one is a claim about pixels: the test fills an
area both ways over six grounds and five inks at **every alpha from 0 to
255** and requires the images to be equal.

The first version of that function did the blend arithmetic itself and
was wrong by one on the blue channel at alpha 29 -- caught on the
sweep's first run. It asks Qt for the blend now, on a single pixel, so
it is bit-exact on every platform rather than on the ones whose rounding
somebody checked. **Matching an x86 desktop's SSE2 rounding by hand is
no evidence at all about the phone's NEON**, and the phone is the
machine this was written for.

## 16.90 The day names were coloured by the weather

`edge_label` draws with whatever pen the caller left set. That is
deliberate -- one caller wants the wind colour for the wind label -- and
the day-name call site never set one.

So the pen it got was whichever the previous block happened to finish
with. That block was the ribbon, which sets a pen per column, so **the
colour of "Mon 14" was the last provenance band in view**: a property of
the weather data.

It survived because the accident was plausible. The band colours are
greys of about the right weight, so the names looked like labels rather
than like a fault, and nothing in the picture said the colour had come
from anywhere.

It was found only when the ribbon stopped setting a pen -- it fills
rectangles now, per sec 16.89.3 -- at which point the names inherited
the GRID colour instead and went visibly dim in the before-and-after
comparison. **A performance change surfaced it by removing the accident
that was hiding it.**

The overlay path was right all along: `edge_label` sets `axis_text`
itself when labels are drawn over the plot, which is what the phone and
the home-screen picture do. So the desktop was the only surface with the
fault, and the fix makes it agree with the phone rather than inventing
an answer.

## 16.91 The curve was the paint, once the fixture had real weather in it

Sec 16.89 fixed four fills and left the wide view at 28 ms. Re-measured
per block on a fixture that carries rain, chance and wind -- which is
the thing sec 16.89.1 says the old one did not -- the answer had moved:

    section                1 day    3 day   16 day
    temperature             5228     6269     9371
    dots                     388     1070     5553
    grid+axis                737      925     2876
    columns+scale+windows    179      556     2453
    rain                     449      650     1705
    ribbon+daynames          263      395     1414
    paintEvent total        7656    10280    23895

**At the view somebody actually drags, the temperature curve is 68% of
the paint.** The first pass never touched it, because on the old fixture
the temperature was a two-value step and cost 1.9 ms.

Split further: halo 3687 us, ink 1849. The curve carries one point per
column and is stroked twice, and the halo pen has `Qt::RoundJoin`, which
is an arc generated at every vertex.

*(The halo is filled rather than stroked since sec 16.114, so that
split describes the code this measurement was taken on. The measurement
stands; the sentence describing the mechanism does not.)*

### 16.91.1 Douglas-Peucker, and the version of it that was wrong

Simplifying the polyline before stroking takes 429 points to 69 at a
hundredth of a pixel, and the measured effect, interleaved within one
process and taking the minimum of three rounds each:

    view      unsimplified   simplified
    1 day        10246          5588      -45%
    3 day        12938          9971      -23%
    16 day       27977         27257      no measurable change

**The wide view does not improve**, and that is the honest shape of it
rather than a disappointment. More weather falls in each pixel there, so
the curve keeps about three quarters of its points -- 506 to 174 -- and
what is saved on stroking is spent on the simplifying, which costs about
100 us a call. Neither is the dominant cost at that width anyway.

**The first implementation was wrong and looked spectacular**, which is
the part worth keeping. It measured each point against the segment from
the last KEPT point to the point AFTER it. The reference line moves
along with the point being judged, so accumulated drift never registers:
it took the same 429-point curve to **7** and would have drawn a polygon
where the weather was.

The number was seven times better than the correct answer and arrived
first. What caught it was not review but arithmetic -- a half-sine two
hundred pixels tall cannot be seven points within a tenth of a pixel, so
either the algorithm or the claim was wrong. **A simplifier that cannot
state its error bound is not a simplifier**, and the bound is the whole
reason it is safe to do this behind the reader's back.

### 16.91.2 Choosing the tolerance by what it does to the pixels

Rendered against the unsimplified output, worst channel difference on an
antialiased edge:

    tolerance   worst delta   vertices kept (of 429)
    0.02              6/255        69
    0.05             13/255        50
    0.1              26/255        32
    0.25            57/255         32

A hundredth of a pixel was not chosen for being conservative. It is the
one whose worst pixel is under what a screen will show, and it still
drops five vertices in six -- because what is being removed is not
detail but the same straight line said hundreds of times.

### 16.91.3 Two tests, because one of them is vacuous alone

The bound is asserted as a bound: every input point lies within the
tolerance of the polyline that survived, measured against the SEGMENTS
kept rather than the vertices, over an arc, a sawtooth, a spike, a flat
line and a staircase at five tolerances.

Sabotaged both ways, and the second is why there are two tests:

- **A simplifier that drops everything** fails the bound at 0.001 with a
  point moved 176.8, and fails the spike test.
- **A simplifier that does nothing at all** PASSES the bound -- keeping
  every point trivially satisfies it -- and is caught only by the second
  test, which requires a straight line of 300 points to reduce to 2.

A distance bound cannot tell a working simplifier from an inert one.
That is this workspace's vacuous pass wearing a proof, and it took a
deliberate sabotage to see it rather than a careful reading.

### 16.91.4 The gate caught the wiring

`simplify.cpp` went into the application and into `test_view.pro`, and
`make style` refused: `test_window.pro` compiles `forecast_graph.cpp`
too, so it includes `simplify.h` and named neither. Without that,
changing the simplifier would not have rebuilt the largest link in the
suite.

It is in `test_view.pro` and `test_window.pro` rather than in
`test_common.pri` because `QPolygonF` is QtGui and the shared file
removes that module.

## 16.92 The sample dots, stamped rather than drawn

With the curve simplified, the wide view was 28 ms spread across three
things rather than one: curve 34%, chance wash 21%, sample dots 20%.
The dots were the anomaly worth chasing -- 369 of them per frame at a
sixteen-day view, costing **16 microseconds each for a circle four
pixels across**.

`drawEllipse` is not a circle primitive. Qt builds a path of four
beziers, flattens it and fills it through the antialiasing rasteriser,
every call. Drawn once into a pixmap and blitted, the same 369 dots cost
**655 us against 5885 -- nine times faster** -- because a blit of a
premultiplied stamp is a memory operation.

Measured interleaved within one process, minimum of three rounds:

    view      drawn    stamped
    1 day      6203      4576     -26%
    3 day      7993      6195     -22%
    16 day    19774     15096     -24%

### 16.92.1 The subpixel offsets are the whole difficulty

A naive blit rounds its destination to whole pixels, so a dot would land
up to half a pixel from the reading it marks -- and would snap BACK as
the view scrolled, which is a shimmer running along the curve during
exactly the drag this work exists to smooth.

So the stamp is rendered at eight vertical offsets and the nearest is
chosen, putting the worst error under a sixteenth of a pixel. Eight
rather than four because an eighth of a pixel starts to show as the
curve scrolls under it, and rather than sixteen because that halves an
error nobody can see and doubles a cache nobody can see either.

**Vertical only, and that is not a shortcut.** `px` is
`plot.left() + x` with both terms integers, so the columns are whole
pixels by construction and a horizontal offset would have nothing to
correct.

Against the unstamped render: 0.02% of pixels differ at a one-day view
with a worst channel difference of 6 of 255, and 0.38% at sixteen days
with a worst of 21. A blit rounded to whole pixels would not have come
close to that, which is the measurement that justifies the eight stamps
rather than an assertion that they are needed.

### 16.92.2 A cache whose staleness only the dots would show

The stamps are built from the palette, so a theme change has to throw
them away. Nothing else in the picture would reveal it if it did not:
the curve, the grid and the ground would all turn light while the dots
stayed dark, and the dots are small.

The test switches theme and requires that no pixel of the DARK ground
survives on a light plot. Sabotaged by removing the one `clear()` from
`apply_palette`, it fails with 30 such pixels.

It carries its own control, because the assertion is that a colour is
absent and an absent colour is exactly what a broken search reports:
the dark render is first required to contain more than a thousand
pixels of the colour being looked for. Without that, the test would
pass just as loudly if the search were wrong.

### 16.92.3 What was measured and left alone

Two other changes work and are not worth what they cost, recorded so
they are not re-derived:

- **Antialiasing off for the chance wash**: -18% of that block, about
  3.5% of the paint. The wash is a large soft area and its top edge
  going hard is more visible than the same change on a thin rule.
- **A bevel join on the curve's halo**: -11% of the curve, again about
  3.5%. And sec 16.91 made this WORSE rather than better as a trade:
  simplifying the polyline removed the shallow vertices, so the joins
  that remain are the sharp ones, which is where bevel and round differ
  most.

And one that does not work at all: **simplifying the chance wash's
outline** with the same Douglas-Peucker used on the curve. It removed 9%
of the points -- 859 to 785 -- and cost more than it saved. A staircase
has a genuine corner at every step, so there is nothing for a tolerance
to discard; the curve simplifies because it is smooth, and the wash is
not. **The technique belongs to the shape, not to the file.**

## 16.93 Where the render ended up, and the wash that would not move

Measured end to end against 623ca85, the commit the slowness was
reported on, interleaved within one session so the machine's state is
the same for both. Minimum of three rounds, on a fixture carrying rain,
chance and wind:

    view      623ca85     now     speedup
    1 day      63139      6556      9.6x
    3 day      53792      9389      5.7x
    16 day     87490     23405      3.7x

Three passes got there: the fills drawn as the shapes they are
(sec 16.89), the curve simplified before stroking (sec 16.91) and the
sample dots stamped rather than drawn (sec 16.92).

### 16.93.1 The chance wash is already doing the fast thing

With the dots stamped, the wash is the largest single item at the view
somebody drags -- roughly 2 ms of 6.6 -- so it was the obvious next
target, and it did not move.

The idea was the ribbon's: coalesce columns that share a top row and
fill those rectangles instead of rasterising a polygon. **It is ten
times slower. 6.6 ms became 61.7.**

The reason is a difference between the two that looks like a
similarity. The ribbon's band changes a handful of times across a view,
so its runs are wide. The chance varies continuously, so 792 columns
give **563 runs, about one and a half columns each** -- a field of
narrow tall translucent strips, which sec 16.89 measured as the worst
shape this engine has. The optimisation reintroduced, at scale, exactly
the defect the first pass removed.

**The polygon was already right and the decomposition was on the wrong
axis.** A polygon rasteriser walks scanlines and emits one wide span per
row; that is the horizontal decomposition, done in optimised C++, and a
hand-written loop would have to use the same axis to be worth anything.

So the wash's cost is the intrinsic cost of blending that area with
antialiasing, and the only lever left on it is appearance -- turning the
hint off is worth 18% of the block and hardens a large soft edge, which
sec 16.92.3 already declined.

### 16.93.2 A patch that does not apply looks exactly like a change that does nothing

Three times in this work a Python patch asserted its anchor, threw, and
never reached the write at the end -- so the file was unchanged, the
build succeeded, the environment variable did nothing, and both arms of
an A/B measured the same code. Twice that read as "no effect" and once
it nearly went into a report as one.

`evidence.md` already says to confirm a sabotage landed, and this is
that rule met from the other direction: the thing to check is not that
the edit was correct but that it EXISTS. The habit now is to grep for a
marker after patching and to make the experiment print something -- the
rect experiment announced "563 rect(s)" before any timing was believed,
which is also where its own explanation came from.

## 16.94 Every error statistic has a floor, and nothing said so

The archive exists to say which band forecasts better, and the numbers
it reports for that had an unstated bound.

**The observations arrive on whole degrees.** Measured on the live
archive: 3067 of 3067, and the wind too at 3068 of 3068, while the
precipitation rate is fractional. That is Weather Underground rounding
its metric conversion, not this program truncating -- `reader.cpp`
rounds nothing, and the fractional precipitation from the same rows
proves the path can carry a fraction.

A forecast cannot be scored finer than the grid it is scored against.
The mean distance from a uniformly distributed value to the nearest
whole number is 0.25, **so a mean absolute error anywhere near 0.25 is
reporting the rounding rather than the forecast** -- and several of the
short leads are at 0.55 to 0.75.

### 16.94.1 How it surfaced: four zeros that were too clean

Reading the report, four bands showed `bias=0.00` exactly. Rounding to
two places can do that, so the stored sums were read at full precision:
`sum_error` was **exactly 0.0** over 30, 29, 12 and 7 samples, while the
absolute errors summed to 28.0, 16.0, 10.0 and 8.0.

Thirty real-valued signed errors cancelling to exactly zero does not
happen. What does happen is integers cancelling, and the rest of those
two rows are integers too. Which is the tell: **the whole of bands 3 and
6 is integer-valued and the whole of bands 2, 4 and 5 is not.**

Bands 3 and 6 are `nowcast` and `hourly`, both Weather Underground.
Bands 4 and 5 are `extended`, which is Open-Meteo, and `corrected`.

### 16.94.2 The consequence, which is a question rather than a fix

*Dissolved 2026-12-20: the stations answer in tenths when asked to (sec
2.6.5.2), so there is no coarse grid to round the forecasts to. A forecast
in whole degrees is now scored for being that, which is fair. The rule is
the same, error against what was measured, so no epoch moves; what was
scored before keeps its floor of 0.25.*

WU's forecasts are already on the same integer grid as WU's
observations. Open-Meteo's are not, so they carry the observation's
rounding on top of their own error.

Suppose the true temperature is 14.3 and the observation reports 14. A
fractional forecast of 14.3 -- exactly right -- scores an error of 0.3.
An integer forecast of 14 scores 0. **Rounding a forecast to the
observation's own grid is a free improvement in its measured skill, and
only one provider gets it.**

It is not obvious how large that is in the current figures, and this
entry deliberately does not claim a size. The pairs are gone: the
verification table keeps sums, and `forecast_pending` rows are deleted
as they are scored, so there is nothing left to re-measure against. What
can be said is that the effect is bounded by about 0.25 and that the
smallest measured MAEs are 0.55 to 0.75, so it is a material fraction of
exactly the comparisons that are closest.

**Whether to score every band on the observation's grid is the
copyright holder's decision, not a defect to fix in passing.** Rounding
each forecast before scoring would put every provider on the same
footing and would measure the finest question the data can answer --
"did it predict the right whole degree" -- but it changes what every
number in the archive means, and there are two weeks of figures
accumulated under the present rule.

### 16.94.3 What was done instead

`--history` now prints the resolution it measured:

    temperature resolution: whole degrees in 1864 of 1864
      so a mean absolute error near 0.25 is the rounding, not the forecast

A count of what arrived rather than a statement about the provider, so a
station that starts reporting tenths says so by itself. `evidence.md`
asks for the method beside the fact; this is the bound beside the
figures it bounds.

## 16.95 A test that compiled, linked, and never ran

The test for the above was called
`the_resolution_is_counted_from_the_data`. It never ran, and the suite
reported "all passed" without it.

**QtTest reads a slot ending in `_data` as the DATA PROVIDER for a test
of the same name without the suffix.** So that method was taken to be
the data function for `the_resolution_is_counted_from_the`, which does
not exist -- and a data function with no test is not listed, not
counted, and never called.

### 16.95.1 Why it took so long to see

Every artifact said the method was there. The generated moc declared 25
methods with the correct slot row. The object file carried the name. The
binary's string table carried it. `strings`, `grep` and a from-scratch
rebuild of the target all agreed.

**Only the runtime metaobject disagreed**, and the instrument that
finally said so was a diff: the 24 slots the header declares against the
23 `-functions` reports, which named the missing one exactly.

The search went through the toolchain first -- stale moc, stale object,
wrong build directory, a second `.moc` on the include path, a duplicate
metaobject in another object file -- and every one of those was checked
and cleared before the name was suspected. **What settled it was a
control**: a slot called `zzz_probe()` added beside it registered
immediately, which meant the problem was not the build but that
declaration. Renaming it to `the_archive_reports_its_resolution` fixed
it at once.

That is the lesson worth keeping. Five careful toolchain checks each
came back clean and none of them was evidence about the cause; one
two-line control was.

### 16.95.2 The gate

`tool/test_slots.py`, wired into `make style` as `style-tests`. It
refuses a slot ending in `_data` when the slot it would feed does not
exist. The rule is exact rather than heuristic, so there is nothing for
anybody to suppress: a real data function has its test and passes.

The tree has **no instances**, which is the honest state of it -- this
is a tripwire, not a cleanup. It carries a positive control that builds
both shapes in a temporary directory and refuses to report anything if
either is classified wrongly, so its silence cannot come from a checker
that has stopped working. Sabotaged: an offender gives exit 1 and names
it, a broken checker gives exit 2 and says no result means anything, and
a clean tree gives 0.

## 16.96 The band that exists to be compared was not in the comparison

`--history` walked four bands. The archive scores five: `corrected` has
been accumulating alongside the others and the diagnostic never printed
it.

That is the one band whose whole purpose is the comparison. Sec 12.5
makes it this program's stated opinion about somebody else's forecast --
drawn in its own colour, never allowed to stand in for a number anybody
reported -- so whether it beats what it corrects is the only question it
raises, and the archive could answer it while the program could not.
Every reading of it so far has been a hand-written SQL query.

### 16.96.1 What it says, now that it can be read

On the live archive, wind, against the band it corrects:

    lead    hourly bias / MAE     corrected bias / MAE
    3h        3.33 / 3.33            0.08 / 1.46
    6h        3.15 / 3.46            0.38 / 2.12
    12h       4.62 / 4.71           -1.32 / 2.57
    1d        5.24 / 5.24           -1.51 / 1.81
    7d+       8.63 / 8.72

Temperature, the same comparison:

    lead    hourly MAE    corrected MAE
    3h        0.83           1.20
    12h       0.71           1.08
    1d        0.55           0.77
    2d        0.68           0.77
    4d        1.30           1.42

**The correction is a large win on wind and a small loss on
temperature**, which matches what sec 16.86 found by hand in a second
archive and now falls out of the program's own output.

### 16.96.2 Why, and it follows from sec 16.94

The wind forecast carries a bias of three to nine kph. The observations
are quantised to whole kph, so that bias is several grid steps wide:
removing it is worth far more than the quantisation costs, and the
corrected band halves or better the error at every lead.

The temperature forecast does not. Its measured bias runs 0.0 to 0.9 --
**smaller than one grid step**, and at several leads it is exactly 0.00
because the errors are integers that cancel. Correcting by a fraction of
a degree then makes things worse in a specific and mechanical way: the
raw forecast and the observation sit on the same integer grid, so a
large share of raw errors are EXACTLY zero, and adding a fractional
offset to an exactly-right forecast moves it off the answer.

Take `hourly at 1d`: n=29, MAE 0.55, sum of absolute errors 16.0. With
integer errors that is about 13 samples at zero and 16 at one. A
correction of 0.2 costs 0.2 on each of the 13 that were already right
and saves nothing systematic on the rest, because the bias it is
removing is 0.00.

**So a correction pays when the bias it removes is wide compared with
the observation's grid, and costs when it is narrow.** That is a
statement about the instrument rather than about either provider, and it
is the same quantisation that sec 16.94 found putting a floor under
every figure in the report.

### 16.96.3 What is NOT claimed

The corrected band and the band it corrects have **different sample
counts at the same lead** -- 18 against 12, 34 against 13, 5 against 33
-- because sec 12.5 gates the correction behind a minimum number of
comparisons. So these are not paired measurements and the temperature
differences, 0.05 to 0.37, are not large against that mismatch.

The wind result is big enough to survive it. The temperature result is
a direction, not a quantity.

### 16.96.4 One list, because there were two

The bands were listed twice in `main.cpp`: once for the report and once
for what `--seed-verification` writes. A band added to one and not the
other is invisible -- seeding writes a score nothing prints, or the
report looks for one nothing wrote, and both read as "nothing has been
checked yet".

They are one array now, so they cannot drift. `every_scored_band_reaches
_the_report` in test_seed seeds a scratch archive and reads it back
through the real binary, which is a claim about the OUTPUT rather than
about the array: it also covers `bbq_band_name` losing a case and the
report filtering a row it should print. Sabotaged by dropping
`corrected` from the list, it names that band exactly.

It carries a control, because every band name is a word that could
appear in the report's prose and a test that only searched for them
would pass against a report printing no rows at all: `observed` must be
ABSENT, which no amount of surrounding text supplies. Pointing the list
at `observed` makes the report print it and the test says so.

## 16.97 The corrected band forecast drizzle every hour for a week

*Fixed 2026-09-10 by flooring the bias; sec 16.97.3 has the decision
and sec 16.97.4 the before and after. What follows is the fault as it
was found, because the reasoning is what chose between the remedies.*

**The rain correction added rain to hours the forecast said were dry**,
wherever the measured bias was negative -- and at the long leads it
was.

Measured on the live archive, the corrected band's own stored forecasts:

    lead bucket   rows   dry   lowest rate
    3h              15    15      0
    6h              12    12      0
    2d              48     0      0.069
    7d             101     0      0.0201
    7d+            101     0      0.0501

**Zero dry hours at 2d and beyond**, and the lowest rate at 7d+ is
0.0501, which is exactly the `-0.0501` bias that bucket subtracts. The
commonest non-zero value in the whole band is a constant 0.1713,
repeated 53 times: a flat offset laid over hours that had none.

The observations for the same station are dry in **1847 of 1864
readings, 99.1%**. So for most of its span the corrected band predicts
light rain, every hour, while the truth is almost always none. Its
measured error says the same: at one day, corrected rain MAE is 0.33
against the 0.15 of the band it corrects.

### 16.97.1 Sec 12.10 reasoned about the other sign

That section considered this and got the case that does not bite:

> On a dry forecast the raw rate is zero, a positive bias corrects it
> below zero, and the clamp puts it back at zero -- an honest dashed
> line lying flat along the baseline.

True, and it is the harmless half. `std::max(0.0, rate)` only ever
raises a value, so it protects the direction where the correction would
go negative and does nothing in the direction where it goes UP. A
negative bias -- a band that has been under-forecasting rain -- turns
every dry hour into a wet one, and no clamp stands in the way.

The rule 12.10 states is that an overlay with no rain in it is not
drawn, because a flat line still has to be read before it can be
dismissed. **This one has rain in it, so it is drawn** -- and what it
draws is not nothing but something false.

### 16.97.2 The real problem is the shape of the quantity

Rain is zero-inflated: dry 99.1% of the time here, with the rest
concentrated in a few wet hours. A MEAN error is a poor summary of that,
and correcting by it is worse -- adding a constant to a distribution
that is almost entirely a point mass at zero moves the whole point mass
off zero, which is wrong in 99 hours to be less wrong in one.

Temperature does not have this shape and neither does wind, which is why
the same additive correction is a large win on wind (sec 16.96) and a
disaster here.

Note this is a SEPARATE cause from sec 16.94's quantisation. That one is
about the observation's grid and applies to temperature and wind; this
one is about the forecast quantity's distribution and applies to rain.
Both make an additive mean-bias correction the wrong instrument, for
different reasons.

### 16.97.3 Decided: floor the bias

**The copyright holder chose the first option on 2026-09-10** -- floor
the BIAS at zero rather than the rate, so the correction may take rain
away from a band that over-forecasts and may never give any to one that
under-forecasts.

One line, in `bbq_corrected_forecast`, before the rate is computed. The
rate clamp sec 12.10 already had stays: it guards a different direction
and is still needed where a band over-forecasts by more than it
forecast.

**What it gives up, stated because it is real**: a band that genuinely
under-forecasts rain stays too dry, and no correction will help it. That
is the cost of the asymmetry and it was chosen with the cost in view.

The three not taken, so they are not re-derived as improvements:
correcting only where the raw rate is non-zero, which is the same
asymmetry with more machinery; a multiplicative correction, which is
right in shape and needs a different accumulation in the archive since
the verification table stores sums of differences; and not correcting
rain at all, which throws away the over-forecast case that works.

### 16.97.4 Measured on the live archive, before and after

The corrected band's own stored forecasts, by lead bucket:

    bucket   before                    after
    2d       49 rows,   0 dry, 0.069   63 rows,  14 dry, 0.0
    7d      125 rows,   0 dry, 0.0201  139 rows,  8 dry, 0.0
    7d+     125 rows,   0 dry, 0.0501  139 rows, 14 dry, 0.0

Every bucket has dry hours again and the lowest rate is nought
everywhere. The rows are a mix -- one forecast is kept per band, valid
time and bucket, so what the old rule wrote for times already recorded
stays until it expires -- and the dry hours appearing at buckets that
had none is the new rule arriving.

**The test is the pair, not the fix.** Sabotaged by removing the floor,
it reports "the correction wet 5 of 5 dry hour(s)", which is the shipped
defect exactly. Sabotaged the other way, by clamping the bias to nought
always, its control reports that 1.0 mm/h with a 0.4 over-forecast bias
did not become 0.6 -- without which a correction that did nothing at all
would have passed.


### 16.97.5 What the floor does to the drawn overlay

Where the bias is floored the correction is a no-op, so the corrected
rain equals the raw rain exactly. Measured on the archive after the
change: at the buckets whose bias is positive every wet hour is still
reduced -- 1h, 3h, 6h and 12h, all of them -- and at the floored ones
some hours come back unchanged, five at 1d and six at 7d.

Mixed within a view that is what it should be: the line is a real
correction that happens to coincide in places. **A view lying entirely
inside a floored bucket is the case to know about** -- past a week, all
of it is `beyond`, whose bias is negative -- and there the whole
corrected rain line traces the raw one.

Sec 12.10 suppresses a corrected rain line with no rain in it, "because
a line that says nothing on a weather graph still has to be read before
it can be dismissed". **The copyright holder extended that to this case
on 2026-09-10**, and it is done: an overlay whose rain is the
forecast's own is not drawn.

It is worse than the empty line rather than merely as bad, which is the
argument for treating it the same way. A flat line at the baseline
plainly says nothing. A line lying ON the forecast says the forecast was
checked and found right -- when what happened is that it was checked,
found too dry, and left alone.

**Compared against the composite at each sample's own instant**, which
is what the correction was computed from, rather than against the drawn
columns. Those carry smoothing and rounding that the overlay is given
separately a few lines later, so two identical inputs could differ there
and hide the case.

Sabotaged both ways: without the suppression an identical overlay draws
1013 pixels of its own ink, and with it suppressed unconditionally the
test's control reports that a correction halving the rain drew none --
which is what "not drawn" looks like from a renderer that has stopped
drawing anything.

### 16.97.6 A baseline, so the decision can be judged rather than trusted

Scored on 2026-09-10, before any forecast made under the new rule had
matured. Every sample here was predicted by the OLD rule, so this is the
fault measured rather than the fix:

    lead   hourly n / MAE     corrected n / MAE
    1h      7 / 0.341         66 / 0.214
    3h     13 / 0.351         66 / 0.324
    6h     19 / 0.292         29 / 0.228
    12h    32 / 0.092         36 / 0.189
    1d     53 / 0.218         48 / 0.356
    2d     65 / 0.256         36 / 0.435
    4d     65 / 0.101         12 / 0.607

**The correction is better exactly where the bias was positive and worse
exactly where it was negative**, and the damage grows with lead time:
six times worse at four days, where the raw band is at its best. That is
the diagnosis of sec 16.97 arriving from the archive rather than from
reading the code, and it is the strongest evidence the decision was the
right one.

The prediction it licenses, which is what makes this worth keeping:
**under the new rule the corrected figures at 12h and beyond should
converge on the raw band's**, because the correction is a no-op there,
while 1h to 6h keep their advantage. If they do not, the reasoning was
wrong somewhere and this table is where to start.

Re-measure with:

    select lead_bucket,
           max(case when band=6 then count end) as hourly_n,
           round(max(case when band=6 then
                     sum_absolute_error/count end),3) as hourly_mae,
           max(case when band=5 then count end) as corrected_n,
           round(max(case when band=5 then
                     sum_absolute_error/count end),3) as corrected_mae
    from verification
    where quantity='precip_rate' and band in (5,6) and station='ISTOCK877'
    group by lead_bucket order by lead_bucket;

**It will take days rather than hours.** One forecast is kept per band,
valid time and bucket, so what the old rule wrote stays until its valid
time passes and sec 12.6 expires it, and the long buckets are the last
to turn over -- which is exactly where the difference is largest.

**And then it still will not answer, which is a fault in this plan
rather than in the archive.** `verification` holds cumulative sums keyed
by station, band, quantity and lead bucket, with **no time dimension**,
and `forecast_pending` rows are deleted once they are folded in. So
every error the old rule made is permanently inside the sum, and there
is nothing left to reconstruct a post-fix score from. The query above
converges only by DILUTION -- asymptotically, and never telling a reader
how much of what remains is historical.

Measured a day after the floor landed, precipitation MAE at
ISTOCK877: the corrected band at four days moved from 0.607 over 12
samples to 0.567 over 27, against the raw band's 0.146. That is the
dilution and not a verdict. At a week and beyond the corrected band now
has no verified samples at all.

**Getting a clean answer is a decision about the archive, and it is the
holder's.** Three ways, and none of them is a tidy-up to be done in
passing.

> **DECIDED, and the first two were both taken.** The precipitation rows
> were zeroed on 2026-09-11 (sec 16.97.8), and the epoch column went in
> the same day (sec 16.120) -- the deletion for the score already
> spoiled, the column so the next rule change needs no deletion at all.
> The third was declined. Left below as written because the reasoning is
> what the decision was made from, and a reader who finds only the
> outcome cannot tell which costs were weighed.

- **Zero the corrected band's `precip_rate` rows** so scoring restarts
  from the fix. Cheapest and immediate. It discards the record of how
  the old rule scored -- though the baseline table above is that record,
  written down before the change for exactly this reason.

  *(It also has a cost nobody named at the time: emptying ONE band
  leaves its score incomparable with the raw band it exists to be judged
  against, until the raw band's later samples outweigh its history. Sec
  16.97.9 has the numbers that nearly got read as a verdict.)*
- **Give `verification` an epoch**, so scores can be sliced by which
  rule produced them. It answers the question properly and every time it
  is asked again, and it changes what every archived number means --
  which is the same ground as the open question at sec 16.94.2, and
  should probably be decided with it rather than before it.

  *(Taken, and the worry in the last clause did not materialise: the
  epoch is per QUANTITY and existing rows keep their meaning, so nothing
  archived changed. Sec 16.94.2 is still open and is still about what a
  number MEANS, which the epoch only says which rule produced.)*
- **Accept the dilution.** Costs nothing, and means the corrected band's
  precipitation score cannot be trusted as a measure of the CURRENT rule
  for weeks, without anything on it saying so.

### 16.97.7 The rule is live, checked at the write rather than the verdict

The verdict above needs days. Whether the new rule is RUNNING does not,
and it is a different question wanting a different instrument: ask the
archive what it has written since the fix, rather than what the scores
say about it.

    select c.lead_bucket, count(*) as pairs,
           sum(case when abs(c.precip_rate - h.precip_rate) < 0.0005
                    then 1 else 0 end) as identical
    from forecast_pending c
    join forecast_pending h
      on h.station=c.station and h.valid_utc=c.valid_utc
     and h.lead_bucket=c.lead_bucket and h.band=6
    where c.band=5 and c.precip_rate is not null
      and h.precip_rate is not null
      and c.issued_utc > 1788993362        -- 00abcef, the floor
    group by c.lead_bucket order by c.lead_bucket;

At the three leads whose measured bias is negative, rows written after
the floor are identical to the raw band 20 of 20 at four days, 20 of 20
at a week, and 16 of 18 beyond. The same query without the date bound,
over rows written before it: 87 of 111 differed, then 125 of 139 and
125 of 139.

**The two that still differ at `beyond` are the rule working rather
than leaking.** A bias is re-derived from whatever has been verified so
far, so its sign can move during a day, and a row written while that
bucket still measured positive carries a real correction and should.
The floor promises that the correction never ADDS rain to a band that
is already too dry -- not that a lead once floored stays floored.

**And the instrument is the point.** `forecast_pending` holds what the
program decided, so it answers about the code that is running, today.
`verification` holds what the weather then did, and cannot answer until
the weather does. Asking the second for an answer only the first has is
how a change gets called unverified for a week when it was checkable in
a minute.

## 16.98 The same measurement, described two ways

Sec 16.19 settled what to say when it never rained: skill is measured
against always predicting the observed base rate, and with no rain that
baseline scores a perfect zero. There is nothing to be better than, so
the quantity is **undefined rather than bad**, and the window says "no
rain in 30" instead of printing a number.

`--history` printed `skill=0.00`.

Same archive, same rows, and a band that correctly said it would stay
dry every time reported as one that knew nothing -- depending on which
surface a reader happened to be looking at. On the live archive that was
five of the rows in the chance section.

### 16.98.1 The trap is that the wrong answer is a valid one

`skill()` answers 0.0 where it cannot divide, and **0.0 is a perfectly
good skill score** -- it is exactly the value for a forecast no better
than climatology. So the number carries no sign that it is a
placeholder, and nothing downstream can recover the difference.

That is what makes this worse than a division by zero would have been. A
NaN propagates and gets noticed; a plausible zero does not.

### 16.98.2 One condition, not two spellings and an omission

The window asked `rain.baseline > 0.0` written out at its call site. The
report did not ask at all. Nothing named the question, so there was
nothing for a second caller to find and reuse -- which is the shape sec
16.90 already recorded for the day names, a helper whose behaviour
depends on something each caller has to remember.

`bbq_brier::has_skill()` names it, `skill()` is defined in terms of it,
and both callers ask it. The report says `skill=n/a (nothing to beat)`
rather than borrowing the window's sentence, because a diagnostic and a
status line are different registers -- what they must share is the
DECISION, not the wording.

### 16.98.3 The fixture cannot reach this case, and that is recorded
rather than fixed

`--seed-verification` writes reliability bins as `happened = said -
drift`, so some bin always rained and the base rate is never zero. The
seeded archive therefore cannot produce a dry bucket, and this branch
has no end-to-end test through the binary the way sec 16.96's does.

It is covered by a unit test on `bbq_brier` instead, which asserts the
RELATIONSHIP -- skill is reportable exactly when there is a baseline to
beat, swept over 101 baselines -- rather than pinning the 0.0, so it
survives somebody changing what the undefined case returns.

Extending the seed to write a dry bucket would close that, and it would
also change what every existing use of the diagnostic produces. Left
alone deliberately, and written down so the gap is visible rather than
assumed covered.

## 16.99 The stamped dots were half size on the phone

Sec 16.92 replaced `drawEllipse` with a cached pixmap and made the paint
a quarter faster. The pixmap was built with `QPixmap(side, side)`, which
carries a device pixel ratio of **1**.

A pixmap is drawn at its logical size, and for a ratio-1 pixmap that is
its pixel count. On a HiDPI surface it therefore covers half as many
logical pixels as it should. Measured at a ratio of 2, the dots covered
**1537 device pixels against 5432** once fixed -- so the marks were
about half the diameter they were drawn at before the optimisation.

**On the phone, and nowhere else.** Every offscreen render this project
makes runs at a ratio of 1, so the six-image before-and-after comparison
in sec 16.92 was structurally incapable of seeing it, and said the
picture was unchanged. It was, on the machine doing the comparing.

### 16.99.1 The ratio is in the device transform, and only there

Three sources were tried and measured before one was right. Painting the
widget into an image with a ratio of 2:

    painter.deviceTransform().m11()          2.00
    painter.device()->devicePixelRatioF()    1.00
    painter.transform().m11()                1.00
    widget->devicePixelRatioF()              1.00

During `QWidget::render` the painter's DEVICE is the widget rather than
the target, so it reports the screen's ratio and not the surface's, and
the user transform is identity because nobody set one. Only the device
transform knows how many real pixels a logical one covers, which is the
question a stamp has to answer.

Following the user transform as well is right rather than incidental: a
stamp should be rendered for the resolution it will be drawn at,
whatever put that resolution there.

### 16.99.2 Three tests that measured something else

The first test rendered the view with the marks on and off, took the
difference as "the dots", and checked whether aligned 2x2 blocks varied.
It passed against the bug. So did the second, which tightened the block
to require all four pixels to be dot pixels. The third counted dot
coverage against ratio, expecting it to grow as the square, and got
12.4x and 30.6x instead of 4x and 9x.

Every one of them was measuring the difference image, and **the
difference image is not the dots**: the curve runs under them and the
dot's fill is the curve's own colour, so wherever they coincide the
difference is empty. The widest-run metric then picked up whole rows
rather than a single mark.

What worked was to stop inferring. `bbq_dot_stamps` is a free function
now -- palette colours, radius, ratio in, a vector of pixmaps out -- and
the test holds a stamp and asks it. **A property of a pixmap is tested by
holding the pixmap.** Sabotaged back to `QPixmap(side, side)`, it fails
on the first ratio that is not 1.

The refactor is worth having on its own: the widget caches what the
function returns, and the thing that has to be right is now a value
somebody can hold rather than a private member.

### 16.99.3 What this says about the sec 16.92 evidence

That section's proof was six rendered images compared pixel by pixel,
and it was honest about what it showed. It could not show this, and
nothing in it said so.

**A render comparison is evidence about the configuration it renders
in.** Every one here runs offscreen at a ratio of 1 because that is what
an offscreen QPA platform gives, so a whole class of defect -- anything
that depends on the resolution of the surface -- is invisible to the
entire method. That is worth knowing before the next change is proved
the same way.

### 16.99.4 And the obvious guard for that is INVERTED

The fix this invites is a cross-resolution comparison: render at a ratio
of 2, scale the result down, and require it to match the ratio-1 render.
That is what resolution independence sounds like, and it is wrong.

Measured, against the very bug above:

    render at 2, downscaled, vs render at 1
                          mean    worst   pixels over 32
    with the bug          0.31      163       679
    fixed                 0.82      233      1504

**The broken version scores better on every column.** A threshold on
this would have rewarded drawing the dots at half size.

The reason is not a flaw in the arithmetic. A higher-resolution render
is SUPPOSED to contain detail the lower one cannot hold -- finer
antialiasing, hinted text laid out on a finer grid, a circle whose edge
has twice the steps -- so the difference between them grows with
correctness rather than shrinking. Drawing the dots smaller made the 2x
render carry less of what the 1x render lacks, and the metric read that
as agreement.

So resolution independence cannot be tested by comparing renders across
resolutions. It has to be asked of the objects that carry a resolution,
which is what `a_dot_stamp_carries_the_ratio_it_was_rendered_at` does --
it holds a pixmap and asks its ratio and its logical size.

Recorded because the paragraph above invites the wrong fix, and somebody
acting on it would add a guard that passes the defect it was written
for.

**The remedy here is narrower than it reads, and sec 16.118 has the
general form.** Asking the objects that carry a resolution caught the
pixmap's ratio, and could not catch either of the two defects that
followed -- both carried the right ratio and were USED wrongly. What
generalises is a same-ratio invariant checked at several ratios: render
against something that must hold of the render whatever the ratio is,
never render against render.

## 16.100 A sanitized suite that is always red is one nobody reads

`make SANITIZE=1 test` exits 1, and has since sec 16.83, for a single
Qt-internal allocation: `QScroller::grabGesture` registers a gesture
recogniser that lives as long as the process, 256 bytes in 16 objects,
one per window the suite builds.

That section judged it correctly -- not a defect and not ours -- and
left the run red. Which is the same fault this project records against a
CI badge that always fails: a result that is red for a known reason
trains everybody to read red as normal, and the next one arrives into a
suite nobody looks at.

### 16.100.1 It cannot be fixed from here, and that was tested

Ungrabbing on destruction is the obvious repair. Measured: it takes the
report from **256 bytes in 16 allocations to 272 in 18** -- the
connection needed to do the ungrabbing allocates, and the recogniser is
not released anyway, because by the time the object is destroyed the
viewport is already going.

Qt owns it. `tool/leaks.supp` says so by name, with the reason, so the
judgement lives where the run happens rather than in a document a reader
of the failure would have to go and find.

### 16.100.2 The suppression is narrow, and that was tested too

A suppression is a claim that something does not matter, and a wide one
switches off the instrument. So the control is not "does the known leak
stop being reported" -- it is **does a DIFFERENT leak still fail with the
suppression active**.

Planted a 256-byte allocation in a test body and ran all four cells:

    suppression   planted leak   result
    off           no             rc=1, Qt's 256 bytes reported
    on            no             rc=0
    off           yes            rc=1, 512 bytes in 17 allocations
    on            yes            rc=1, 256 bytes in 1 allocation

The last row is the one that matters: with the suppression active the
planted leak still fails the run, and the report names only it. The
instrument is intact and one allocation quieter.

**And the first attempt at the plant was not detected at all.** It was
`volatile int *deliberate = new int[64];` with no use of the value, and
nothing was reported -- optimised away, or never treated as lost. That
looked exactly like a suppression swallowing it, which would have been
the wrong conclusion drawn from a control that never ran. Writing to the
array and printing the value made it real. **A sabotage that does not
land reads as a gate that does not fire**, which this project has now
recorded three times in one session.

## 16.101 The message accused the station of the provider's lateness

Sec 16.79 measured Weather Underground's history endpoint running
thirteen and a half hours behind its own current endpoint, across three
stations at once, and noted what this program says while it happens:

    observed   FAIL  ISTOCK877 has not reported for 13 h 28 min

It called that sentence "TRUE of the endpoint that was asked" and left
it. On 2026-09-08 it cost an hour: a fetch reported the station quiet
for 12 h 20 min, the reading looked like a station dying the way the
previous one had, and finding out otherwise meant going to the provider
by hand. The current endpoint had answered in the same round, fifteen
minutes old.

**The program already knew.** It fetches `current` alongside `observed`,
so a reading newer than the observed band's newest row is the history
endpoint being late rather than the station being quiet. Both sentences
now carry the same measured staleness, because that is the right number
for "is the archive advancing" either way. What differs is who it names:

    observed   FAIL  the history endpoint is 12 h 27 min behind;
                     ISTOCK877 itself reported just now

### 16.101.1 The evidence arrives after the question

The first attempt read the composite where the staleness is measured,
in the observed reply's own handler, and changed nothing. Replies come
back in whatever order the network gives them and on that run the
observed one was first, so there was no current band to consult.

So the measurement stays where it was and the VERDICT moves to the point
where a round settles, which is the first moment every band this round
fetched is present. That is where verification already happens, for the
same reason.

It is held in a member between the two, which is the shape that has bitten
this flow before -- two observed replies once shared one slot and swapped
their checks. Only the today-branch reaches it, since a reply holding a
day that has ENDED returns by the other path, so there is one writer per
round. Taken as a maximum anyway, because the cost is nothing and the
alternative is trusting that argument to stay true.

### 16.101.2 A branch that could not fail, found by sabotaging it

`bbq_history_is_behind` is a free function for the reason
`bbq_observed_day_has_ended` is one: the suite blocks the network, so a
decision only reachable through a reply is a decision nothing can test.

It began with a guard returning false when there was no current reading.
Sabotaged away, **every case still answered the same** -- a missing
reading arrives as nought, and nought is further from now than any
staleness this can be asked about, so the comparison already answered
false. The guard documented an intention the arithmetic held, and could
not be made to fail.

It is gone, with a comment saying why nought needs no special case, and
the test keeps the case: the behaviour is what the caller depends on and
should not become wrong quietly.

The two sabotages that DID fail named their case exactly -- "a station
answering now was called quiet" and "a genuinely quiet station was
blamed on the provider".

### 16.101.3 The suite caught the timing change

`a_station_that_stops_reporting_is_named` drove `check_day_is_whole` and
expected the complaint at once. Moving the verdict to the settle point
broke it, which is the test doing its job on a change to the flow it
pins.

It drives both steps now, and gained the case that prompted all this: the
same staleness with the station answering must name the endpoint. Without
that, the test would have passed on a program that had lost the ability
to tell the two apart.

## 16.102 Discovery threw away what it found and called it nothing

`--discover` looks up the stations near a point and REMEMBERS them --
`remember_station` and `set_discovery_origin`, both writes. It opened
the archive and discarded the result.

With the store shut it looked the stations up, threw them away, and
said:

    discover: remembered 0 station(s) near 59.33,18.07

exiting 0. Which is the sentence a genuinely empty sky produces, so the
failure is indistinguishable from the answer.

Reproduced by pointing `--history-path` at a path that cannot be opened,
and the same run with a usable one says `remembered 10 station(s)`.

### 16.102.1 One surface of three

`open_history` has three callers. `fetch_once` prints "history
unavailable" and carries on; the window puts the same thing in its error
line and draws anyway, because sec 12 says the applet still works
without an archive. Both were right and both said so.

`--discover` was the third, and the only one that could not carry on
without the store, since the count it prints IS the number of rows it
wrote. It was also the only one that said nothing.

That is the shape this project keeps meeting: a value with several
consumers where one is not wired, and the unwired one is invisible
because the others are right. Found by asking which status-returning
calls discard their result, which `evidence.md` names as a lens and sec
12.13.2 already paid for once with `record_observations`.

It refuses now, non-zero, before looking anything up.

### 16.102.2 The test needs no network, by construction

The store is opened before anything is fetched, so the refusal happens
first and the whole path is reachable in a suite that blocks the
network. A test that needed the lookup could not live there at all.

Its control is that the old output must not be producible: the message
must not carry the count's own phrasing. **The first version of that
control was wrong in the strict direction** -- it forbade the word
"remembered" anywhere, and the refusal itself uses it in explaining that
nothing could be remembered, so the test failed against the fix. A
control stricter than the claim is still a broken control; it just fails
in the direction that gets noticed.

Sabotaged back to the discarded return, it fails with the old sentence
quoted in the message.

## 16.103 The archive scored the verdict and the report showed the
## ingredients

Sec 12.20 added a fourth quantity, `grill`, on 2026-09-04: the verdict
itself, scored beside the temperature, rain and wind it is made of. The
store has been accumulating it ever since -- **789 samples across 28
buckets** on the live archive.

`--history` walked three quantities. The verdict was not one of them.

The window already had this right, and says why in its own comment: the
verdict "is the last thing added to the store and the first thing a
reader actually wants -- the three ingredients say whether the numbers
were right, and this says whether the ANSWER was." The diagnostic for
reading the archive reported the numbers and not the answer.

It reports it now, first, ahead of what it is made of:

    grill error, by band and lead time:
      hourly at 1d:     n=29  bias=-0.04  MAE=0.06
      corrected at 1d:  n=24  bias=-0.06  MAE=0.07

Which is a useful thing to have been unable to see: on a nought-to-one
scale, the grilling verdict at a day out is within about 0.06.

### 16.103.1 The same fault as sec 16.96, on the other axis

That section found a BAND the report did not walk and made the two lists
one so they could not drift. This is the same fault in the QUANTITY
dimension, and it had drifted the same way -- the report's three and the
seeding diagnostic's three, in separate places, neither reached when a
fourth was added to the store.

So the quantities are one list now as well, and it carries the scale
each needs, because the seeding does and the report does not: a degree,
a tenth of a millimetre an hour, a few km/h and a fraction of a verdict
are different sizes, and a fixture using one number for all four would
not resemble anything the store holds.

**Finding the first should have found the second.** Sec 16.96 fixed the
band list and did not ask whether the loop's other dimension had the
same problem, when the answer was one grep away and the fault was
already three days old.

### 16.103.2 The guard covers both dimensions now

`every_scored_band_reaches_the_report` seeds a scratch archive, reads it
back through the real binary, and required every band to appear. It
requires every quantity to have a section too, and keeps a control for
each: a band nothing scores must be absent, and so must a quantity --
without those it would pass against a report that printed no rows at
all.

Sabotaged by dropping `grill` from the shared list, it names that
quantity exactly.

## 16.104 The third list, unified before it drifted

Sec 16.96 found a band the report did not walk and sec 16.103 a
quantity, both because the same list was written out twice -- once for
`--history` and once for `--seed-verification`. The loop has a third
dimension, the lead buckets, and it was written out twice as well.

It had not drifted yet. It is one list now so it cannot, which is the
cheapest moment to do it: the other two cost a band and a quantity going
unreported for days before anybody noticed.

**What the guard covers, measured rather than claimed.** The test
asserts the whole SET of buckets in the report, so it fails when one is
dropped from the shared list -- "missing [4d]" -- and when one is added
to the list but not to the test.

**It does not catch a bucket added to the ENUM and not to the list.**
Grown the enum by one, added its name, left the list alone: the report
never prints it, the test never expects it, and the two agree about its
absence. The test passed.

That is the direction a new lead time would actually go wrong in, and
the comment on the test said it was covered until the experiment said
otherwise. What stands against it is the compiler --
`bbq_lead_bucket_name` switches without a default, so a new value warns
there, and whoever silences that warning is one grep from the list.

## 16.105 A test that failed for seventy-eight minutes a day

`a_station_that_stops_reporting_is_named` failed at 00:59, on nothing to
do with the change being made at the time.

A station is quiet when its newest sample is TODAY'S and more than
forty-five minutes old. In the first forty-five minutes after midnight
no sample can be both, and this test looks back seventy-eight -- so the
scenario is unrepresentable before 01:18. **The suite was wrong for
seventy-eight minutes of every day**, which is five percent of the time,
and had been since it was written.

Found because a session ran past midnight. Nothing else would have
surfaced it: a run at any other hour is green, and a run in the window
looks exactly like a real regression in whatever was being changed --
which is how it presented, and cost the change under it a diversion.

### 16.105.1 The fix is a moment, not an offset

`check_day_is_whole` and `report_observed_staleness` take an optional
`now_utc`, nought meaning "ask the clock", which is what the program
always passes. The test names half past midday, so every offset it uses
stays inside its own day whatever hour the suite runs at.

**Injecting it into one half was not enough, and passing at midnight
hid that.** The first version anchored the staleness measurement and let
the reporting step read the clock -- so at 00:59 the fixture's current
reading sat in the FUTURE, the freshness came out negative, and the
comparison went the right way for the wrong reason. In the afternoon the
same test would have failed. Both halves take the same moment now, and
the reason is written where the parameter is.

### 16.105.2 Checked against clocks rather than reasoned about

Reading the code says the injected path takes no clock. That is what the
previous version's comment said too. So the suite is run under six
timezones spanning UTC+14 to UTC-11 -- Kiritimati, Niue, Kathmandu, Sao
Paulo, Stockholm and UTC -- which moves local midnight and therefore
which day every offset falls in, without touching the system clock.

All 217 pass in each. That is a property of the whole suite worth having
and not only of this test: a fixture that quietly depends on the hour is
invisible until the hour comes round.

### 16.105.3 `make test-clocks`, and what it took to trust it

Timezones move which day an offset falls in and are a proxy for the
hour. `faketime` is on this machine and is the direct instrument, so the
check is a target: the suite at six readings -- 00:05, 00:30, 01:10,
12:00, 23:50 and 23:59:30 -- chosen for the boundary rather than spread
evenly, with the afternoon one as the control that says the sweep can
pass at all.

Not part of `check`. It runs the whole suite once per reading and is a
deliberate act, like the sanitized build.

**It refuses when faketime is absent rather than skipping.** A check
that needs a tool it cannot find and says nothing is indistinguishable
from one that ran, and this is exactly the class that hides in that
difference.

Both halves were then tested, and the first attempt at one of them was
wrong:

- **Does it catch the defect?** Reintroducing the clock dependence fails
  the sweep at 00:05, 00:30 and 01:10 and passes at 12:00, 23:50 and
  23:59:30 -- the seventy-eight-minute window, drawn out by the
  instrument.
- **Does it refuse without faketime?** The first control prepended an
  empty directory to `PATH` and left `/usr/bin` on it, where faketime
  lives, so the sweep ran normally and reported success. **The control
  was wrong and read as the guard being wrong.** Re-run against a `PATH`
  holding symlinks to the fourteen tools the recipe needs and nothing
  else, it refuses with exit 2 and says how to install it.

The `help` text also said six gates when there are ten. Corrected while
the file was open, which is the sort of count `evidence.md` says goes
stale precisely because nothing re-derives it.

## 16.106 The other half of the same sentence

Sec 16.101 stopped the staleness message accusing the station of the
provider's lateness. Rendering the window afterwards, to check the
render work had not broken the full composition, showed the sibling
branch still doing it:

    last error: observed: 2026-09-08 returned only 121 rows, ending
    13 h 56 min before the day did -- the archive has a hole in it

True, and it reads as a fault in this program's storage. The cause was
Weather Underground's history endpoint sitting fourteen hours behind its
own current one, which sec 16.79 measured and which **fills in by
itself** once the endpoint catches up. A reader told the archive is
holed, and not told it is self-healing, has been handed the alarming
half.

It now says which it is:

    2026-09-08 returned only 121 rows, ending 13 h 56 min before the
    day did -- the archive has a hole in it; the station is answering,
    so this is the provider's history endpoint lagging and should fill
    in

Same complaint, with the cause appended where it is known and left off
where it is not.

### 16.106.1 Found by looking at the picture

Nothing prompted this but running `--shot` to confirm the day's render
changes had not broken the full window, and reading what the status line
said. The suite was green, the gates passed, and the message had been
wrong the whole time.

**Sec 16.103 is the lesson and it did not take.** That section recorded
that fixing one dimension of a fault should prompt asking whether the
other has it -- and sec 16.101 fixed the staleness branch of this exact
function without looking at the branch beside it. The answer was
fourteen lines away.

### 16.106.2 The same deferral, and the suite caught it again

The short-day complaint is held to the settle point for the reason the
staleness one is: naming the cause needs the current band, which arrives
in its own time. Both are separate members, because a backfill reply and
a today reply take different branches and can both fire in one round.

`a_finished_day_that_comes_back_short_says_so` expected the complaint at
once and broke, exactly as its sibling did in sec 16.101. It drives both
steps now and gained the new case.

Its control is the one that matters: an EARLIER complaint, made with no
current band in the composite, must not carry the reassurance.
Sabotaged to claim the hole heals unconditionally, that control fails by
name -- without it the test would pass against a program that told
everybody their archive was self-healing whatever the evidence.

## 16.107 The caption was moved off one line onto the other

Sec 3.19.2 found the "bias-corrected" caption drawn through the
temperature trace and fixed it by choosing the side from that trace's
position: above the head normally, below it when the correction runs
below the forecast.

It says nothing about the corrected line itself. That line STARTS at the
caption's anchor and runs to the right underneath it, so wherever the
correction climbs, it climbs through its own label.

Seen by rendering the mobile layout, whose plot is taller and narrower,
so the same rise covers more vertical distance across the caption's
hundred and twenty pixels. The desktop shot of the same minute has it
clear, which is why nothing had noticed.

Both lines are consulted now, and the side that collides gives way. If
both collide the original rule stands: something has to be chosen, and
the trace sec 3.19.2 was written for is the more important of the two to
stay off.

### 16.107.1 The fix for one collision nearly caused the other

The first version checked only the corrected run. That is enough to move
the caption off the line it labels, and it moves it exactly where sec
3.19.2 had moved it away from -- the temperature trace. **A fix that
undoes a previous fix passes every test either of them left behind**,
because each was written about its own line.

So the check asks about both, through one helper, with the temperature
trace built as a polyline across the caption's span rather than looped
over separately. Two questions with one answer, which is also what made
it testable.

### 16.107.2 A pixel test could not have done this

The caption and the line it labels are drawn in the SAME colour --
`palette.corrected` for both -- so nothing about a rendered image
distinguishes the two. A test that counted coloured pixels inside the
caption's box would pass on a picture where the line ran straight
through the text.

`bbq_box_meets_polyline` is the decision, and the test asks it directly:
a point inside, points on each edge, points outside on four sides, an
empty line, and the case that prompted it -- a run starting level with
the box and climbing through it, which a helper looking only at the
first vertex would miss. Its control is the same rise moved below the
box, without which the test would pass against a helper answering true
for everything.

Sabotaged both ways: never colliding fails on the point inside, always
colliding fails on the point above.

## 16.108 A diagnostic that drew nothing and said nothing

`--shot --cursor 700` produced a picture with no readout in it. Which
looks exactly like a picture of a graph that has no readout, so the next
ten minutes went into establishing that the readout works.

It does. Swept on a fixture at 820 pixels wide, the readout draws for
every column from 0 to 710 and for none above -- the plot is 710 columns
there, and a cursor outside it correctly draws nothing.

**The range is not fixed and cannot be put in `--help`.** The plot is
the window less its gutters, and the right gutter is sized to the widest
axis label, which depends on the weather: 710 columns on the fixture and
**690 on live data in the same window**, because the rain labels were
wider that minute.

So the shot says it, after rendering, which is when the geometry exists:

    shot:   --cursor 700 is outside the plot, which is 690 column(s)
            wide here -- no readout was drawn

Silent when the cursor is in range, and silent when no cursor was asked
for.

### 16.108.1 The same class as sec 16.102, found the same way

`--discover` looked its stations up, threw them away and reported having
remembered none. This drew no readout and reported success. Both are a
diagnostic doing nothing and saying nothing, and in both the silence is
indistinguishable from the ordinary answer.

Neither was found by a sweep. Sec 16.102 came from asking which
status-returning calls discard their result; this came from **looking at
a picture and not understanding it**, which is what `--shot`'s own help
text says the option is for.

### 16.108.2 Not covered by the suite, and why

`--shot` fetches before it renders, so a test driving the binary would
need the network -- and test_seed, the only test that runs the program,
exists precisely because it can check things that need no network.

With no network the composite is empty, `paintEvent` returns on its
"No forecast data yet" branch, and the plot rectangle is never set, so
the guard sees a width of nought and says nothing. That is the right
behaviour and it also means the message cannot be reached offline.

Checked by running all three cases against live data instead: out of
range says so with the real width, in range is silent, and no cursor at
all is silent. Recorded rather than asserted, so the next person knows
it rests on that.

## 16.109 On a light wallpaper the curve grew black warts

The home-screen widget draws the graph over a scrim that is **the
wallpaper's own colour at 0.75 alpha** (sec 16.23), so a light wallpaper
gives a light ground. The halo under the temperature curve, and the ring
around each sample dot, are both drawn in `m_palette.background` -- the
dark theme's plot ground, which in a widget render is not what is
behind them.

Rendered against a pale ground and magnified, the curve is a red line
with a black outline, and the sample dots survive as **black bumps
protruding below it**, each with a speck of red left showing. The dots
are drawn before the curve (sec 16.32.1, deliberately, so a ring cannot
cut the line), so the curve's halo covers their middles and only their
rings stick out.

On the desktop's dark scheme none of this is visible: halo, ring and
plot ground are all near-black, and the dots read as red specks on the
line. **The defect is not in the drawing but in the assumption that the
palette's background is the ground** -- true everywhere except the one
surface that has no ground of its own.

### 16.109.1 Not introduced by the stamping

Sec 16.92 replaced `drawEllipse` with a cached stamp and sec 16.99 fixed
its resolution. Neither changed the geometry: the stamp draws the ring
then the fill, in the same colours and at the same radii the two
drawEllipse calls used. The bumps predate both.

### 16.109.2 Decided: halo in the ground it lands on

**The copyright holder chose the first option on 2026-09-10.** The halo
under the curve, the ring round each sample dot and the halo under the
"bias-corrected" caption all take `ground_behind()`, which is the
contrast ground where one has been set and the palette's background
where it has not.

The objection recorded against doing it -- that a condition like this is
"a second way for the same element to be drawn" -- is answered by where
the condition lives. There is ONE rule, `ground_behind()`, named once
and read at all three sites; what varies is its input, and only one
caller ever sets a contrast ground: `bbq_pose_graph_for_picture`, for
the duration of a widget render.

### 16.109.2.1 The warts go and the dots go with them

**Stated because it is a real trade and not a clean win.** Rendered over
a pale wallpaper after the change, the curve is a clean red line and the
sample dots are faint pink specks beside it.

The reason is the same geometry that made them warts. A dot sits ON the
curve and the halo is wider than the line, so the halo covers it; what
was ever visible was the RING peeking past the halo. When the ring was
the dark background against a pale ground it peeked loudly, and now that
it matches the ground it does not peek at all. Only the few tenths of a
pixel by which the dot's red fill exceeds the halo's half-width still
shows.

So on the widget, "mark samples" now draws almost nothing. That is
better than warts and it is not nothing lost, and it is left as it
stands rather than answered with a second conditional -- reversing sec
16.32.1's draw order for this surface only would be exactly the "second
way to draw the same element" the option above was careful to avoid.

### 16.109.2.2 The test's control is the on-screen render

Asserting that a colour is ABSENT from a picture is the shape that
passes when nothing was drawn. So the test first renders the graph
unposed and requires more than a thousand pixels of the dark background
to be there -- it is the plot's own ground on screen -- and only then
requires none of it in a render posed over a pale wallpaper.

Sabotaged back to `m_palette.background`, it reports 806 such pixels and
names what they are.

### 16.109.3 ~~The widget's graph has no rendered test at all~~ CLOSED

`bbq_write_widget_picture` is entirely inside `#ifdef Q_OS_ANDROID`, so
it does nothing on this machine and the existing tests check
`bbq_pose_graph_for_picture` instead -- the settings it changes and puts
back, which is the fault sec 16.35 was written for.

What none of them do is LOOK at the result. The posing can be perfect
and the picture still wrong, which is what this is.

**Closed by sec 16.119.** Only two questions in that function were ever
Android's -- whether a widget is placed, and what shape it wants -- and
everything else came out of the guard as `bbq_render_widget_picture`,
which a test now calls to produce a picture and inspect it. The header
above is struck through rather than deleted: the diagnosis was right,
and `git log -S` on its own words is how the next reader finds what it
cost to act on.

### 16.109.4 One of them looks now

`the_posed_picture_draws_a_curve_that_clears_its_ground` renders the
posed graph over the scrim and asks two things: that the temperature
curve's colour clears the floor against the ground it lands on, which is
the whole reason the poser takes a ground, and that the curve is
actually IN the picture.

**Its control refused the first fixture.** A pale wallpaper is the
obvious hard case and is not one: Weather Underground's red already
clears #d8dce0 at 3.74, so the clamp would have had nothing to do and
the test would have passed whether or not it ran. The ground is
#636464 now -- LXQt's "Silver", which harmonization.md names as the
measured worst case, because a colour tuned for near-black or near-white
has nowhere to go in the middle. The red is at 1.15 against it.

**And the first pixel assertion failed on a correct picture.** It looked
for the clamped colour exactly, and found none: the curve is a
two-pixel antialiased line at a fractional position, so it need never
cover a whole pixel. Near the colour rather than equal to it.

Sabotaged by removing the clamp from the poser, it fails naming the
colour and the ratio: "#d5202a is at 1.15035 against its ground".

This does not cover sec 16.109 itself, and cannot: the warts are a look
that has not been decided, and a test asserting the present appearance
would pin the thing under discussion.

## 16.110 The marks do not sit on the curve, and that is the feature

Looking at a rendered shot after a day of paint changes, the sample
dots appeared to sit three to six pixels BELOW the temperature curve
rather than on it, in the stretch either side of the day divider. Every
ingredient of a real defect was present: the dot placement had been
rewritten that day (sec 16.92), the stamp is blitted at an integer
origin with a chosen subpixel offset, and `drawPixmap` positions in
logical coordinates while `stamp.height()` counts device pixels -- a
pairing that IS wrong on a scaled display and had been wrong here a few
hours earlier (sec 16.99).

**The measurement disproved it rather than failing to confirm it.** A
placement error is a displacement, and a displacement cannot scatter:
across the seventy columns where a dot separates from the curve, 34 sit
above it and 36 below, mean +0.24 px.

> **There WAS a displacement, and this measurement could not see it
> (sec 16.117).** The marks are centred using the stamp's size in DEVICE
> pixels against a LOGICAL position, so they land `side * (ratio - 1)/2`
> up and to the left -- and that is identically zero on the machine this
> was measured on. On the phone all 320 measured dots sit above their
> curve, by about a degree.
>
> The reasoning above is sound and its premise was local. **A
> displacement proportional to (ratio - 1) cannot scatter and cannot be
> seen at a ratio of one either**, so "it scatters, therefore nothing is
> displaced" holds only where it was taken. Everything below about the
> smoothing is still true and is still the reason the marks do not sit
> exactly on the line. What produces symmetric scatter is
smoothing. The drawn curve carries the smoothing and rounding that the
column's own value does not -- the same distinction sec 16.97.5 leans on
when it compares the corrected rain against the composite rather than
against the drawn columns -- so the marks show where the readings are
and the line shows what the graph made of them. **The gap is the
smoothing, drawn.**

Which sec 3.11.3 had already said, in the section that motivated the
marks in the first place: the marks say where the data is and the curve
says what is drawn between. The answer was in the design document before
anybody went to the pixels, and a session that "fixes" this will be
moving the reading onto the line and deleting the only visible evidence
of how far the line was moved.

**The shape of the near-miss is worth more than the answer.** The
suspicion was cheap and correct to have. What nearly filed it as a
defect is that the crop chosen to look at happened to be a stretch where
the scatter fell one way, and six dots below a line is a convincing
picture of an offset. The discriminator was not a better look at the
same crop -- it was counting both sides over every dot in the frame.

## 16.111 A count in prose, replaced by a gate that asserts the partition

Sec 16.58 recorded which source files no test links: **24 of 28**, with
the four exceptions named. Re-measured, the tree holds 30 and the same
four are out -- so the RULE held perfectly and the NUMBER rotted, which
is the shape `evidence.md` names as the one that always does: a
present-tense countable claim about the tree's own shape, in a document
that is quoted rather than re-derived. Nothing in the ordinary course of
work brings a prose count together with the tree it describes.

Writing 26 of 30 buys the same rot again on the next file. What replaces
it is `tool/test_links.py`, run by `make style`.

### 16.111.1 The half that is usually left out

The obvious gate refuses a source no project links. This one also
refuses a **waiver whose file has since been linked**, and a **waiver
naming a file that no longer exists**.

Those two are what make the first worth anything. A bare exception list
is a claim; a list that cannot grow, shrink or go stale without the gate
saying so is a guarantee -- `evidence.md`'s population assertion, where
an empty cell is asserted along with the partition so that nothing can
be added to it unnoticed. Without them the waiver list is exactly the
kind of ignore list that switches a gate off by instalments.

The four waived, each with its reason in the tool rather than here, so
that the reason travels with the thing it excuses: `main.cpp`, whose
argument parsing was extracted to `cli/options.cpp` where test_cli does
link it; `net/probe.cpp`, whose predicate is what a live server replies
(sec 16.61.2); `net/tls_backend.cpp`, which needs a real installation's
plugin path; and `wu/fetch_once.cpp`, which talks to the provider.

### 16.111.2 Matched on the path, not the basename

Two files may share a name. A basename match would find the linked one,
report success, and let the other through -- a gate passing for the
wrong file, which is worse than no gate because it is quoted afterwards.
The tree has no duplicate basenames today; matching on the path below
`src/` means it never has to be checked again.

### 16.111.3 Watched failing, three ways

A transient `src/graph/zz_sabotage.cpp` made it name that file and exit
1, and removing the file put it back to green -- which tests the wiring
to the real tree, not just the checker.

The checker itself carries a control that runs on every invocation and
covers all three refusals on a synthetic tree. Gutting the unlinked
branch makes the control refuse with `no result below means anything`
and exit 2, so the gate cannot go quietly blind: a probe whose failure
mode is silence has to demonstrate on every run that it can speak.

## 16.112 Where the long view's time goes, and one instrument that cannot say

Sec 16.91 measured the simplifier at a view where it reduced 429 points
to 69. At sixteen days it reduces **870 to 811** -- seven per cent
against eighty-four.

**That is the code's own prediction, not a surprise**, and reading the
comment above `curve_tolerance` before theorising is what kept it from
being written up as one: "noisier weather keeps more points and saves
less ... the tolerance bounds the ERROR, and the speed is whatever the
data allows." What was missing was the magnitude. Sixteen days across a
thousand columns puts about twenty-three minutes in each, so consecutive
columns differ by far more than a hundredth of a pixel and there is
nothing collinear left to drop. The saving is real at a day and gone at
a fortnight, by design.

So the phase to look at is not the simplifier. Across every run the
frame's cost concentrated in **stroking the temperature curve**, which
is done twice -- the halo and then the ink (sec 16.32) -- over a polyline
of eight hundred points, with the corrected overlay's two passes behind
it. The simplify step itself was consistently under a millisecond.

> **This conclusion was wrong, and sec 16.115 has the measurement that
> replaced it.** On the phone the whole of drawing is under 4 ms and the
> curve is 1.1 of it, while 95% of the frame was a cache being emptied
> once per mouse move. The ratio above is real and is a ratio between
> two small things: what it could not show is the large thing sitting
> outside the phases it compared. **A profile taken on a machine at load
> average 27 is a measurement of that machine**, and the section below
> says so about the absolute numbers without noticing that it applies to
> the ranking as well.

**The absolute numbers are withheld deliberately.** They were taken at
load average 27 with two other sessions building, and the same binary
rendering the same view gave totals between 28 and 132 ms. A ratio that
holds across every run under contention is worth something; a
millisecond figure taken there is worth nothing, and quoting one would
put a number nobody can reproduce into a document that gets quoted.

### 16.112.1 A live shot is not an A/B instrument, and the control said so

The obvious next question -- what a larger tolerance costs in pixels at
THIS view -- was attempted by rendering `--shot` at each tolerance and
differencing. It is invalid, and the control caught it twice before any
conclusion was drawn:

- **Two renders at the SAME tolerance differ.** Whole-image: not equal.
  Restricted to the plot, away from the status line's clock: worst
  channel delta 5/255 over 3145 pixels, because `now` advances between
  runs and antialiasing spreads a sub-pixel shift.
- **The data itself moves.** One run in the sweep reported 701 input
  points where its neighbours reported 870: a refetch had changed the
  covered columns. Differences of 233/255 over tens of thousands of
  pixels followed, which no sub-pixel tolerance can produce.

Had the control been skipped, those deltas would have read as a crisp
verdict that even 0.05 is visually unacceptable -- a true-looking number
produced entirely by the instrument. **Sec 16.91.2 did it the right way
and its method is the one to reuse**: render against the unsimplified
output of the SAME data, from a fixture, where nothing can move between
the two arms.

### 16.112.2 The tolerance cannot buy speed, and the reason is the algorithm

The question sec 16.112.1 could not answer with a live shot -- whether a
larger tolerance would pay -- turns out not to need a stopwatch at all.

**Douglas-Peucker preserves the PATH, so it cannot reduce the AREA.**
Every point it drops lies within the tolerance of the polyline that
survives, so the simplified path is within a hundredth of a pixel of the
original everywhere. A stroke is that path dilated by half the pen
width, and two paths that close together dilate to regions whose areas
differ by about tolerance times length -- some two per cent here. The
rasteriser fills the same pixels either way.

So simplification can only save PATH CONSTRUCTION, never filling. For a
wide pen the fill is the larger half, which is why the saving measured
at a day did not repeat at a fortnight even before the vertex counts
came in.

Sec 16.91.2 proves the same thing from the other side without meaning
to: at a day it drops seven points in ten and the worst pixel moves
6/255. A change that removes most of the vertices and none of the
picture has removed none of the area either.

### 16.112.3 What the long view actually costs, from the picture

Matched renders at one size, so the numbers compare:

    view      points in   after simplify   ink area
    1 day        870           249          2 127 px
    3 day        870           637          3 481 px
    16 day       870           804         10 931 px

The input is 870 at every view because the curve carries one point per
pixel column, which the plot's width sets. What changes is how much of
the plot the curve crosses.

Twelve and a half ink pixels per column at sixteen days looked like
jitter and is not: **the crop shows sixteen diurnal cycles**, each
climbing and falling the full height of the plot, so a column on a
steep limb is nearly vertical and covers ten pixels of it. The area is
the weather, drawn correctly.

Which leaves the levers that change area or the cost of covering it --
the halo's width, the antialiasing, or filling the halo as spans rather
than stroking it (sec 16.90's trick, which took the other fills from
paths to memfills). Not the vertex count.

**The lever chosen from this list was worth ten times at the thing it
does and one per cent of the problem** (sec 16.115). The list was not
wrong about the levers; it was drawn up from a profile that could not
see what actually cost the frame. Any of those changes the
picture, so each is a decision to put to the holder with a measurement
beside it, taken on a quiet machine.

## 16.113 Most pointer moves were repainting the whole plot to change nothing

The widget has no partial repaint. `paintEvent` reads `event->rect()`
only to fill the background and draws everything else in full, and every
handler asks for a repaint with a bare `update()`. So a pointer move
cost the entire picture -- of which the temperature curve alone is the
largest phase (sec 16.112).

`mouseMoveEvent` asked for one on EVERY move:

    m_cursor_column = column;
    update();

The readout follows the COLUMN. `m_cursor_column` is the only cursor
state the class holds, and nothing drawn depends on how high the pointer
is -- so a move straight up and down, or sideways inside one pixel
column, redrew the whole plot to produce the identical image. A pointer
reports far more often than the plot has columns, and a finger resting
on a touch screen reports while it rests, so most moves were that kind.

It repaints when the column changes, and when dragging -- the exception
that is not an afterthought, since a drag has already moved the view
under the pointer, leaving the picture stale where the column is not.

### 16.113.1 grab() cannot see this, and would have passed

The suite's `paint_once` forces a paint with `grab()`, which paints on
demand whether or not anything requested one. A test built on it would
count a repaint after every move and report the fix working before it
was written -- and report it working just as loudly after somebody
removed it.

So the test shows the widget and drives the real event loop, counting
paints in an overridden `paintEvent`. It also asserts that the widget
painted at all before measuring, because on a platform that never paints
a suppressed repaint and an absent one are the same number.

Sabotaged back to the unconditional `update()`, it fails on the vertical
move with `Actual (graph.paints): 2, Expected (1): 1` -- through the
assertion under test rather than through a neighbour.

### 16.113.2 What it does not do

Panning still redraws everything, and should: the view moves, so the
picture is genuinely stale. The frame cost measured in sec 16.112 is
unchanged, and this buys nothing for a drag.

What it removes is the repaint that was never needed, which is the
commonest one. The remaining levers on the frame itself all change the
picture and are recorded at the end of sec 16.112.3 for a decision with
a measurement beside it.

## 16.114 The halo, filled as spans rather than stroked

Chosen by the copyright holder from the three levers left at the end of
sec 16.112.3. The temperature curve was drawn twice -- a wide pen for the
ground under it (sec 16.32) and then the ink -- and the wide one is now
built as aligned opaque rectangles, one run of columns at a time, with
antialiasing turned off for them. The ink is unchanged.

It is built from the UNSIMPLIFIED curve. The fill follows the line a
column at a time, and a simplified segment spanning many columns would be
filled to its bounding box, which is a rectangle where the curve is a
diagonal.

### 16.114.1 Two models of the shape, both measured, both wrong first

A stroke is the curve fattened by half a width in every direction. Two
ways of reproducing that per column were tried and neither survived a
measurement.

**Extending each column by half the width** leaves the ink outside its
own halo: the ink is stroked too, so at a sharp turn it reaches sideways
into the next column while a span stops at the segment's own. 16 ink
pixels on bare ground on a flat line, and -- the part worth noting --
`the_curve_clears_the_floor_against_whatever_it_crosses`, which exists
for the flat-cap defect of one bare side in 1490, failed at the same
moment on the real graph. **The guard written for the previous version of
this mistake caught the new one.**

**Extending by half_width * sqrt(1 + slope^2)** is the vertical cut
through a band around an INFINITE line, and it is right for one: a
sixteen-day view climbs steeply, and a band that steep does reach that
far. It is wrong for a segment ONE COLUMN long, because the offset edges
that would carry it have moved out of the column. Measured against the
stroke it replaces: **2012 pixels covered that the stroke never drew**,
on a curve 160 columns wide -- a visibly fatter line.

What is correct is the pair: a disc at every point, which is the pen's
round join and round cap, and a segment term that joins one disc to the
next. Neither alone.

### 16.114.2 The margin, and which error to keep

Whole pixels and Qt's rasteriser both add a little. Measured: the stroke
covers 16,72 for a cap of radius 3.3 centred on 20,70, which is 3.6 away
-- so Qt paints a round cap about half a pixel past the ideal disc.

    margin   missing (3 shapes)    excess (3 shapes)
    0.6      0, 0, 18              170, 64, 213
    0.9      0, 0, 0               680, 2810, 1185
    1.2      0, 0, 0               850, 3084, 1416

0.6 is kept. Driving the shortfall to zero costs seventeen pixels a
column of halo the stroke never drew, and the shortfall carries no ink:
the coverage test proves nothing inked sits on bare ground. **A fringe
the eye cannot find is a better error than a line that is visibly
fatter.**

### 16.114.3 The test that has teeth is the one comparing to the stroke

`the_filled_halo_covers_every_pixel_the_ink_touches` is the property that
matters and it is not sufficient: it passes with the segment reach set
flat, because the graph hands this a point per column and a disc at every
column already traces the curve. It cannot see the term.

`the_filled_halo_is_the_shape_of_the_stroke_it_replaces` renders both and
compares, so it catches the shape going wrong in EITHER direction -- 1700
pixels short with the discs removed, 506 too many with the infinite-line
reach restored. A replacement is judged against the thing it replaces,
which is a stronger question than whether it is good enough on its own.

The third test is a performance property that would regress silently
because the picture is identical either way: a flat run must coalesce
into one fill rather than three hundred.

### 16.114.4 What it costs, counted rather than timed

    view      curve points   fills   area filled
    1 day        870          461     8 116 px
    16 day       870          847    29 511 px

One antialiased stroked path over 800 points becomes 847 aligned opaque
rectangles. Coalescing halves the count at a day and does almost nothing
at sixteen, where every column on a steep limb has its own extent.

**No timing is recorded.** The machine was at load average 27 with two
other sessions building, where the same binary rendering the same view
gave frames between 28 and 132 ms. The counts above are what the change
does; whether that is the win it should be is a measurement still owed,
on a quiet machine.

## 16.115 The phone's 8 frames a second, and where they actually went

Measured ON the Galaxy Z Fold 3 rather than inferred from the desktop,
which had been pointing at the wrong thing all along. Per frame, while
dragging a sixteen-day view:

    setup   68 552 us        <- 95% of the frame
    curve    1 476 us
    grid       786 us
    readout    454 us
    axis       424 us
    total   72 343 us        <- about 8 frames a second

Split further, the column reduce was **52 us** and the four interpolation
passes **53 us**. The cost was one block: the grilling windows, at
**65 252 us**.

Which was supposed to be impossible. Sec 16.57 had already moved that
scan out of the paint for costing 195 ms over a year of span, and cached
it on the composite. The cache was correct. **It was being emptied a
frame before every read**: `set_composite` is what forgets the windows,
and the `view_changed` handler called it on every mouse move of a drag.
Counted on the phone: **120 recomputes over 125 frames.**

The handler's own comment said what it needed -- "this fires on every
mouse move of a drag, so it must be cheap when the answer is already in
memory" -- and `set_view_range` duly returned early without reading
anything. It just never said so, and the caller pushed the composite
back into the graph regardless. **The saving was real and stopped at the
function that made it.** It returns a bool now, and the caller rebuilds
nothing when nothing was read.

### 16.115.1 What it bought

Same phone, same workload, same swipes:

    per-frame paint    72 343 us  ->   5 168 us
    the window block   65 252 us  ->   1 015 us
    frames in the run        150  ->       850
    frame rate           8.2 fps  ->   118 fps

Fourteen times, and the paint is now 5.2 ms where the target was 4.

**118 frames a second is the panel, not the program.** The Fold's display
peaks at 120 Hz -- `dumpsys display` reports 48, 60, 96 and 120 -- so the
app now paints every frame the screen can show, and nothing further in
the paint is visible to anybody looking at it.

Re-measured with the labels aligned, the frame no longer has a dominant
item: curve 1139 us, grid 1030, readout and axis 961, chance 496, ribbon
383, windows 312, the preamble 288, rain 265, and everything else under
70. The column reduce is 63 us and the four interpolation passes 68.
What is left is mostly text.

**The lens the fault suggests was swept and came up empty**, which is
worth recording so the next reader does not sweep it again: the graph's
only other cache is the dot stamps, forgotten in `apply_palette` and
`set_layout`, neither of which fires while dragging; and `view_changed`
has exactly one handler, the one fixed here.

### 16.115.2 Three measurements that lied first, and the controls

**Total process CPU cannot see this.** Ticks over a fixed drag were 1280
to 1341 before and 1137 to 1203 after -- no change worth reporting. The
reason is that a cheaper frame is not a cheaper drag: the app repaints
as fast as it can while a finger moves, so it saturates either way and
spends the saving on more frames. **The metric had to be per frame, not
per second of dragging.**

**The desktop profile pointed at the drawing.** Under load it made the
curve stroke look like half the frame; on the phone the whole of drawing
is under 4 ms and the curve is 1.5. A profile taken on a machine at load
average 27 is a measurement of that machine.

**And an A-B-A control killed an 11.5% result.** The span-halo build
measured 1134-1159 ticks against the old build's 1280-1306, which reads
as a win. Re-measuring the same build after reinstalling gave 1304-1341
-- higher than the thing it beat. Launch-to-launch variance is about
18%, larger than the effect, and without the third leg the drift would
have been published as a speedup.

What the halo change is actually worth was settled by interleaving the
two implementations inside one process, one frame each, in thread CPU
time -- this project's own technique from sec 16.89, and the only one
here immune to that drift:

    fill  83.8 us      stroke  832.9 us      n = 50 each

Ten times faster at the thing it does, and 0.8 ms of a frame that was
72 ms. **A real improvement to 1% of the problem**, which is the honest
description of it, and it was chosen off a desktop profile that could
not see the other 95%.

### 16.97.8 Zeroed, on the holder's instruction, 2026-09-11

Sec 16.97.6's re-measurement could not answer while the old rule's
errors sat inside cumulative sums with no time dimension. Of the three
ways out, the holder chose the first: restart the corrected band's
precipitation scoring from the floor.

**What was removed, in full, because after this the sums are the only
place it existed:**

    station    bucket  count  sum_error  sum_abs   sum_square
    ISTOCK877     0      88     2.7426    14.1235    14.3034
    ISTOCK877     1      91     6.9483    21.7618    24.1612
    ISTOCK877     2      44     1.9493    10.0151    13.8193
    ISTOCK877     3      49     2.0820     9.6970    10.6098
    ISTOCK877     4      63     3.2861    20.9631    20.8247
    ISTOCK877     5      51     4.8450    22.8527    22.3837
    ISTOCK877     6      27    -0.6825    15.3182    17.4548

Seven rows, one station; no other band, quantity or station had any.

**Deleted rather than set to zero, and the two are the same to this
program.** `bbq_history::verification` guards `count <= 0` and returns
an empty record before dividing, so a zero row and an absent row read
identically; and the writer is an UPSERT, so the next verified forecast
recreates whichever row it needs. An absent row says "nothing recorded",
which is what is true.

**The proof, stated before the delete and checked after** (sec
`evidence.md`, a mechanical change carries one): nothing outside band 5
/ `precip_rate` may move.

    rows in verification        120  ->  113
    rows matching the target      7  ->    0
    sum of count elsewhere     6402  ->  6402
    sum of absolute error      11772.383907  ->  11772.383907

**What to expect now.** The corrected band has no precipitation score at
all until forecasts made under the floor verify, and the short leads
fill first. A reading taken before then is not a cautious number, it is
an absent one -- `has_skill()` and the count guard already say so, and
the status line reads the hourly band, which was not touched.

**And the thing this does NOT fix**, so that nobody reads the new score
as more than it is: the table still has no time dimension. The next rule
change to precipitation faces exactly this question again, and the
answer will again be either another deletion or the epoch column of sec
16.97.6, which remains open and belongs with sec 16.94.2.

## 16.116 The filled halo was a staircase on a scaled display

Sec 16.114 replaced a stroked halo with aligned opaque fills and never
once mentioned the device pixel ratio. It is the same omission sec 16.99
made in the sample dots, from the same instinct: an optimisation that is
exactly right at a ratio of one, on the machine it was written on.

**These fills are the only quantised rectangles in the paint.** Every
other rectangle in `paintEvent` is a `QRectF`; the stroke they replaced
was resolution independent. Built a LOGICAL column at a time, the halo's
edge can land only on a 2.75 device-pixel grid on the phone, against a
half width of 9.1 device pixels -- a third of it.

**Rendered side by side against the stroke at that ratio it is not an
arithmetic nicety, it is a staircase.** Which is what settled it: the
pixel counts were arguable and the picture was not.

### 16.116.1 A partial fix that measured almost nothing

The first attempt snapped only the vertical extents to device pixels and
left the columns logical. Measured against the stroke at 2.75:

    logical columns          missing 85   extra 5606
    vertical snapping only   missing 112  extra 4860
    device space throughout  missing 0    extra 1736

Thirteen per cent off one number and a worse figure on the other. The
reasoning behind it was wrong in a specific way worth keeping: the
error is dominated by the HORIZONTAL stepping, because a span is one
column wide whatever its height, and half a fix aimed at the other axis
could not touch it.

So the whole construction runs in device pixels now and the rectangles
are converted back at the end. At a ratio of one it is the arithmetic it
replaces, to the pixel: 18 and 213 before and after.

**And the fidelity no longer depends on the ratio.** Divided by area,
the excess is 213 at a ratio of one and 230 at 2.75, where it was 741
before -- the scaling costs nothing now.

### 16.116.2 Measured on the phone, and the arithmetic held

The prediction written here while the phone was unplugged was that
device columns mean about 2.75 times as many fills, so the 83.8 us of
sec 16.115 should become roughly 230. Measured, interleaved one frame
each in thread CPU time as before:

    fill  244.6 us      stroke  692.9 us      n = 970 each

**244.6 against a predicted 230**, which is six per cent, and still
2.8 times cheaper than the stroke it replaces. The stroke's own figure
moves between runs -- 832.9 us in sec 16.115 against 692.9 here -- with
the view and the data, which is exactly why the comparison is
interleaved rather than taken from two runs.

**Its control was worth having.** The phone is shared with another
session, and the first attempt at this measurement found `se.vibes.
beerssh` holding the screen: a screenshot taken for this section showed
that project's host list, not this one's graph. The run above checks
which activity is resumed before and after, and the first pass was
discarded because the check came back empty rather than because
anything was wrong.

**It matters less than it did.** That saving is 0.45 ms of a frame that
now runs at 5.1 ms against a 120 Hz panel, so nothing about it is
visible to anybody. The staircase was, and on the device it is gone:
at ten times magnification the halo's boundary against a grilling
window's shading steps at device-pixel scale, where the logical version
stepped in blocks a third of the halo's half width.

## 16.117 Every sample dot on the phone sat above its own reading

Found by looking at a screenshot of the phone, which is the first time
this feature had been looked at anywhere but the desktop.

    columns holding one dot and one curve   320
    dot ABOVE the curve                     320
    dot BELOW                                 0
    mean offset                     -40.6 device px  (-1.05 C)

Sec 16.110 had measured these same marks on the desktop -- 34 above, 36
below, mean +0.24 px -- and recorded that the scatter is the smoothing
made visible. That is true, and it is a measurement of a machine whose
device pixel ratio is 1.

**The stamp's size is in device pixels and the position it is drawn at
is not.** Sec 16.99 fixed these dots being half size by making the
pixmap device-sized and telling it the ratio, so it draws at the correct
logical size. The blit kept centring it:

    QPoint(int(px) - stamp.width() / 2, ...)

`width()` counts device pixels; `px` is logical. The mark therefore
lands `side * (ratio - 1) / 2` up and to the left of the reading it
marks -- **six pixels at a ratio of two, measured, against six
predicted** -- and exactly nothing at a ratio of one.

**So sec 16.99's fix introduced this, and every check since could not
see it.** The size was corrected and the placement was not, on a machine
where the placement error is identically zero.

### 16.117.1 What the wrong measurement cost

Sec 16.110 is the entry that nearly buried this. It investigated the
right thing -- dots not sitting on the curve -- reached a defensible
conclusion, and closed with a rule: a placement error is a displacement
and cannot scatter, so symmetric scatter proves there is no
displacement.

The logic is sound and the premise was a measurement taken at ratio 1.
**A displacement that is proportional to (ratio - 1) is invisible to
every test on the machine the tests run on**, and the entry's own
argument then reads as a reason not to look again.

It has been corrected in place rather than left to be read as it stands.

### 16.117.2 Asserted on the pixels, at three ratios

The placement is a free function now, so a test can hold the stamp: draw
it at the computed origin into a sheet carrying the ratio, take the
centroid of everything that is not bare ground, and require it within a
pixel of the reading. That covers the sizing and the placement together,
which matters because these two defects are the same arithmetic in
opposite directions.

Ratios 1, 2 and 2.75. Before the fix it failed at 2 with the dot marking
40,30 centred on 34,24.

### 16.117.3 Confirmed on the phone

Same measurement, same station, the build before and after:

                        before          after
    paired columns        320             43
    dot above / below   320 / 0        30 / 13
    mean offset       -40.6 px        -8.0 px
    range         -75 .. -20 px   -22.5 .. +19.5 px

**The collapse from 320 paired columns to 43 is the clearest part.** A
pair is a column where the dot and the curve are separate runs of red;
once the marks land on the line they merge, and only the ones the
smoothing pushes clear of it stay countable. The picture agrees: the
dots straddle the curve now, where every one of them floated above it
in a band of its own before.

What is left is two-sided and about a fifth of a degree -- sec 16.110's
smoothing, which was the right answer to the wrong question.

## 16.118 The guard for resolution independence that does work

Two defects in two days were invisible at a ratio of one and obvious on
the phone: the halo's fills quantised to logical pixels (sec 16.116) and
every sample mark centred with a device-pixel count (sec 16.117). Both
were introduced by work that was checked, carefully, on the desktop.

Sec 16.99.4 says what does NOT guard this, and it is measured rather
than argued: rendering at two ratios and comparing is INVERTED, because
a higher-resolution render is supposed to carry detail the lower one
cannot hold, so the difference grows with correctness. It scored the
half-size dots better than the fix.

Its remedy -- ask the objects that carry a resolution -- caught the
pixmap's ratio and could not have caught either of these, because both
objects carried the right ratio and were used wrongly.

**What works is a SAME-RATIO invariant, checked at several ratios.** Not
render against render, but render against something that must be true of
it whatever the ratio is:

- **Against a resolution-independent reference.** A stroked wide pen is
  correct at every ratio by construction, so the filled halo can be
  required to match it -- at 1 and at 2.75, each compared with itself
  (sec 16.116). The reference is the thing being replaced, which is
  usually available precisely when this class of bug is introduced.
- **Against the geometry it claims.** A mark says it is centred on a
  reading; draw it and take the centroid (sec 16.117). That covers the
  size and the position together, which matters because those two
  defects were the same arithmetic in opposite directions.

Neither compares two renders, so neither inherits sec 16.99.4's fault.

**Swept for anything else of the class, and it is empty.** The only
constructs in the paint whose behaviour depends on the ratio are the ones
that quantise or hold a pixmap: the dot stamps and the halo spans, both
now covered. `widget_picture` passes its LOGICAL size to a painter that
carries the ratio, which is correct; `tray_icon` never sets a ratio, so
it has one space throughout. Every other rectangle in the paint is a
`QRectF` and every path a `QPolygonF`.

**And the standing lesson is about where to look, not what to fix.**
Nothing on this machine could see either defect -- not the suite, not
the sanitizer, not the style gates, not a deliberate investigation of
the very dots that were wrong, which measured them at ratio 1 and
concluded they were fine. Both took a screenshot of the phone. **A
project that ships to a scaled display and verifies on an unscaled one
has a blind spot the size of that difference**, and the only instruments
that have ever found anything in it are a device render and an invariant
that holds at more than one ratio.

### 16.109.5 Somebody looked at the widget picture at last

Sec 16.109.3 records that `bbq_write_widget_picture` sits inside
`#ifdef Q_OS_ANDROID`, so no test on this machine reaches it and the
suite checks the POSING instead. The output had therefore never been
inspected. Pulled off the phone with `run-as`, at
`files/widget.png`, 885 by 546:

    ground     #151819  alpha 191     the scrim, three quarters opaque
    halo, ring #505253  alpha 255     opaque, in the assumed ground
    curve      #ec8187                Weather Underground's red, clamped

**It is correct, and the opaque halo is the point rather than a
blemish.** The scrim lets the wallpaper through, so the ground under the
curve is not knowable from inside this program -- which is exactly what
sec 16.32 says the halo is for, and what makes the contrast clamp's
guarantee hold: the curve clears its floor against #505253 because the
halo puts #505253 there, whatever the wallpaper is doing.

The marks straddle the curve here too, so sec 16.117's fix reaches this
surface; before it they sat above the line on this picture as they did
on the graph.

**What this is not is a test.** It is one look at one render, taken
because the phone was plugged in. The gap sec 16.109.3 names is still
open, and the only thing that closes it is a way to produce this file
without a device.

## 16.119 The widget's picture, testable at last

Sec 16.109.3 recorded that `bbq_write_widget_picture` sits entirely
inside `#ifdef Q_OS_ANDROID`, so no test here reaches it and the suite
checks the POSING instead -- "the posing can be perfect and the picture
still wrong, which is what this is."

**Only two questions in it are Android's**: whether a widget has been
placed at all, and what shape it wants. Everything else -- borrowing the
graph, the scrim and the ground, posing, rendering, drawing the reading
over the top, and landing the file by rename -- is the same everywhere,
and is the whole of what can be wrong with the picture.

So it is `bbq_render_widget_picture(source, reading, shape, path)` now,
outside the guard, which now holds only what Android answers -- whether a
widget is placed and what shape it wants -- and the broadcast that tells
it the file has changed. (This said "narrowed to the two calls that need
it", which was not true when it was written: four JNI operations remain
in that function and `bbq_schedule_background_fetch` has a guard of its
own.)
`draw_reading` came out with it: it had been inside the guard, which is
most of why the picture was unreachable.

### 16.119.1 Three sabotages, and the two assertions that failed them

The properties are the ones measured off the phone in sec 16.109.5, and
they are a PAIR: the scrim must let the wallpaper through, and the
ground under the curve must not. A picture can satisfy either alone.

    no reading drawn      -> 0 near-white pixels
    picture filled opaque -> 0 translucent pixels of 83600
    posed with no ground  -> 0 pixels of the ground colour #505253

### 16.119.2 It passed three times before it tested anything

Worth recording in full, because every step looked like progress.

**First it asserted the wrong objects.** `scrim.alpha() < 255` is a fact
about `bbq_widget_scrim` and holds however the image is filled -- proved
by filling it opaque, which it passed. And `opaque_ground > 0` claimed
to check the curve's ground while counting any opaque pixel at all,
which the reading's own ink satisfies.

**Then the fixture drew nothing.** The picture was 98% scrim with the
number on it and the words "No forecast data yet" -- and every assertion
passed on that. Three causes, found one at a time by dumping the image
and looking:

- a fixed epoch in 2023, where the poser follows the present;
- `bandful` does not set a zone, and the sibling test that works does;
- **and the killer: `set_view` before `set_composite`.** The view change
  emits `view_changed`, whose handler asks the feed for the range and
  pushes the feed's composite into the graph -- empty, here. That is sec
  16.115's own wiring, defeating a test of it.

**What found it was not a better assertion.** It was writing the picture
to a file and looking at it, which is what the `--shot` option's help
text has said all along: looking at the picture is how layout defects
actually get found. Three rounds of strengthening assertions moved
nothing, because the assertions were fine and the picture was empty.

### 16.119.3 And the device path still works

The extraction moved the whole body of the picture out of the guard, so
the half that no test can reach is the half that was rewritten. Checked
on the phone rather than assumed: installed, launched, and the file at
`files/widget.png` was rewritten within seconds -- which exercises
`anyPlaced`, the shape query, the new call, the rename and the refresh
broadcast, none of which exist on this machine.

The picture is the same one:

    885 by 546          the shape Android asked for
    #151819 a=191       the scrim
    #505253 a=255       the halo, opaque
    #17aadb a=255       the ribbon

**A file whose timestamp moved is the whole assertion here**, and it is
worth naming as a weak one: it says the path ran, not that it ran
correctly. What says the second is the colours above matching what the
previous build wrote, and the test in sec 16.119 covering everything
between the shape and the file.

## 16.120 The verification table has an epoch

Added on the holder's instruction, from the three ways out of sec
16.97.6. A verification row is a running sum with no time in it, so a
change to the rule producing the numbers is invisible inside it ever
after: the old rule's errors stay in the sum and dilute asymptotically,
never saying how much of what is left is historical. That is why sec
16.97's floor could only be judged by deleting the rows it had spoiled.

Rows carry the epoch they were written under, reads ask for the current
one, and a bump starts a clean score while leaving the old one in the
file to be looked at.

**In the FILE, and that is the whole of the promise today.** Nothing in
the program can show a superseded epoch: `verification()` asks for the
current one and every report is built on it, so an old score is reachable
with `sqlite3` and by no other means. That is deliberate as far as it
goes -- a report describing the current rule should not mix in numbers
another rule produced -- but "kept to be looked at" is doing more work in
that sentence than the program supports, and somebody wanting the
comparison will have to write the query.

**Per quantity, because that is the grain a rule changes at.** The rain
floor changed nothing about temperature or wind, and a single epoch
would have discarded their history along with the rain's -- which is the
opposite of what the holder asked for when only the precipitation rows
were zeroed.

### 16.120.1 The migration, and what it must not lose

SQLite cannot add a column to a primary key, so the table is rebuilt.
That makes this the one migration in the program that can lose data.

**Existing rows are stamped with the CURRENT epoch of their own
quantity, not with nothing.** Those rows were produced by today's rules;
stamping them zero would have excluded every score in the archive on the
morning the column landed.

Asked of `PRAGMA table_info` rather than of `user_version`, because the
stamp is a claim about the file written by whoever made it and the
column list is the file. They agree in every case anybody has met, and
when they do not it is the shape that decides whether the next statement
works.

Run against a copy of the real archive first, then the archive, then the
phone's -- which is a second file with different contents, and the only
one of the three that nobody could have tuned the migration against:

    desktop        before        after
    user_version        1            2
    rows              120          120
    sum of count     8305         8305
    sum of |error|  17345.466063  17345.466063

    phone          before        after
    user_version        1            2
    rows              125          125
    sum of count    15218        15218
    sum of |error|  31423.014705  31423.014705

Both at epoch 1 afterwards, and no row in either lost a digit.

**And the rows are still being READ**, which the sums cannot show. A
migration that preserved every number and left the epoch-scoped query
finding none of them would pass everything above. On the phone, one
minute after the new build launched, the widget picture it wrote carries
14022 pixels of the bias-corrected overlay -- a line that exists only if
the correction found verification rows to build it from -- with no
`no such column` or `QSqlError` anywhere in the log.

### 16.120.2 A promise kept by hand, said out loud

Nothing can detect that a scoring rule has changed. The epoch is a
constant bumped in the same commit as the rule, and **a rule changed
without a bump leaves the old errors in the new score** -- exactly the
state this column exists to escape, arriving by the one route it cannot
guard.

It is written where the numbers are rather than where the rule is, which
is the wrong end for whoever edits the rule. The correction's own code
points at it; that is the whole mitigation, and it is weaker than a
check.

### 16.120.3 The test that passed with the filter deleted

Two tests: an old-shaped archive gains the column and keeps its rows,
and a row from another epoch is not read.

The second one was decoration at first. It wrote the extra row one epoch
ABOVE the live one -- and a reader with its epoch filter deleted returns
the right answer anyway, because the live row sorts first. Measured: the
sabotage passed.

**A superseded row belongs BELOW the live one, which is also what the
world will contain**, and then the unfiltered query returns it and the
test fails. The fixture is the assertion here; the QCOMPARE was correct
in both versions.

The first test asserts the migration as SUMS read back through the
program rather than as a row count, because a rebuild that dropped a
column's contents would keep the count.

## 16.121 Two of my own claims from this morning were false

Swept every countable claim written into this document today and checked
it against the tree rather than reading it back. Fifteen or so; two were
wrong, and both were mine, written within an hour of the work they
describe.

- **Sec 16.120.2**: "the correction's own code points at it", of the
  epoch. `correction.cpp` mentioned neither the epoch nor the section.
  The pointer was worth having, so it was added rather than the sentence
  softened.
- **Sec 16.119**: the widget extraction left "the JNI narrowed to the
  two calls that need it". Four JNI operations remain in that function
  and a second function has a guard of its own. The code was right; the
  sentence was reworded.

**They share a shape.** Both are SUMMARY sentences -- the clause at the
end of a paragraph saying what the change amounts to -- and both describe
work as though it were done: one invented a mitigation, the other
inflated a count. Neither is catchable by re-reading, because both are
fluent and neither contradicts anything nearby. What caught them was
counting the thing: `grep -c QJniObject`, and grepping `correction.cpp`
for "epoch".

**And the two wanted opposite repairs**, which is the part worth
carrying. One sentence was ahead of the code and one was wrong about it,
so softening both would have discarded a pointer worth having, and
implementing both would have written a guard nobody needed. The question
to ask of a false claim is which of the two it is before deciding what
to do with it.

The claims that held were the measured ones -- pixel counts, frame
times, row sums. It is the prose that summarises a change, not the
number taken from a run, that needs checking against the tree.

### 16.120.4 Four things found by reading it back rather than running it

None of these failed a test. They came from exercising the feature with
`--history-path` and from checking what sec 16.120 claimed against what
the tree contained.

**The version stamp could outlive its shape.** The rebuild commits and
the stamp is written after it, so a process dying in that window leaves
a migrated table claiming to be the old one -- and the early return for
"already has the column" was the only code that could ever have noticed,
and did not. The migration keys off the shape, so behaviour was right
and only the stamp rotted; a later migration keying off the number would
have read one wrong since a crash nobody saw. Reconciled there now,
proved by setting the stamp back by hand and reopening: 1 to 2, 180 rows
and their sums untouched.

**`grill` was missing from the epochs table.** It turned up under the
fallback when `--seed-verification` wrote one. Nothing was wrong -- the
fallback returns 1, which is its epoch -- but the list is the
enumeration of what gets scored, and grill is the second largest
quantity in both real archives: 1956 samples on the desktop and 3392 on
the phone.

**And the fallback is not a safety net for a misspelling**, which is
what that near-miss actually showed. *(Closed since, by sec 16.120.6:
there is one table now and the names have one spelling, so this route no
longer exists. The paragraph stands because it is why the change was
made.)* A name in the table that does not
match what `quantity_name` writes takes the fallback silently, so the
day somebody bumps that entry the bump does nothing at all: rows keep
arriving under the old epoch and the score it was meant to restart goes
on accumulating. That is the exact failure the column exists to prevent,
arriving through the mechanism meant to prevent it. Said where somebody
editing the table will read it.

**The epoch was invisible in the one place it will be noticed.**
`--history` reports scores read from the current epoch and never said
which, so a bump would empty a whole section with nothing to separate a
deliberate reset from a broken archive. The header names it now:
`grill error, by band and lead time (epoch 1):`.

### 16.120.5 One reader deliberately spans epochs

`verified_count(station)` sums `count` over the whole table with no
epoch filter, and that is the eighth statement naming `verification` --
found by counting them rather than by remembering which four had been
changed.

It is right unfiltered, and the reason is what it is asked for.
Sec 16.14 uses it to tell a fresh install from an archive that has
worked but has nothing AT THIS LEAD: measured on a phone with 500
samples banked and the line claiming the archive had done nothing. That
is a question about the archive's lifetime, not about the current
record, so rows from a superseded rule answer it correctly -- the work
was done, whatever scored it.

**It goes slightly wrong for a few days after a bump**, and nobody has
seen that yet because no epoch has ever been bumped. The applet will say
"none at 4d yet" while every other lead is empty too, implying current
scores elsewhere that do not exist. The alternative is worse: filtered,
it would say "none yet" and read as a fresh install on an archive with
months in it, which is exactly the sentence sec 16.14 was written to
remove.

Recorded rather than changed, because there is no behaviour to fix
today -- every row is epoch 1 -- and because the honest third message,
"the rule changed and scoring restarted", is a sentence somebody should
decide to add rather than one that should appear as a side effect of
this note.

### 16.97.9 The deletion broke the comparison the numbers are for

Fifteen hours after the corrected band's precipitation rows were
deleted, the archive reads:

    lead   hourly n / MAE      corrected n / MAE
    1h      13 / 0.186          43 / 0.000
    3h      21 / 0.256          45 / 0.827
    12h     46 / 0.159           8 / 0.175
    4d     104 / 0.284          24 / 0.859

**None of that says the correction is worse, and reading it that way is
the mistake this entry exists to prevent.** The two columns cover
different spans: band 5 was emptied last night and band 6 was not, so
the corrected figures are fifteen hours of one autumn day and the raw
ones are a fortnight. Different weather, not different skill. The sample
counts say so plainly once looked at -- the corrected band has MORE
samples at the short leads despite a twentieth of the time.

**And that is a cost of the deletion nobody named when it was made.**
Sec 16.97.8 zeroed one band of one quantity, which is the smallest thing
that could restart the score -- and it made that score incomparable with
the band it exists to be compared against, for as long as the raw band's
history dominates.

**An epoch bump would not have done that.** `bbq_scoring_epoch` is per
QUANTITY, so bumping precipitation moves every band's rows for it at
once: the corrected band and the raw band start together and stay
comparable from the same instant. That the epoch is the better
instrument here was not the argument for adding it -- the argument was
being able to tell old errors from new -- and it is worth writing down
because the next person facing this choice will be reading sec 16.97.6's
three options, where it is not mentioned.

Nothing is wrong today; the deletion is done and the archive will
recover as the raw band's post-deletion samples accumulate. What must
not happen is somebody quoting the table above.

### 16.97.10 A snapshot, so the comparison can be made after all

Sec 16.97.9 says the two bands are incomparable because one was emptied
and the other was not. That is true of the sums as they stand and not of
what can be done with them: the raw band's totals are cumulative, so
recording them NOW makes every later reading a difference over a known
window.

Band 6, `precip_rate`, ISTOCK877, at 2026-09-11 15:54 +0200:

    lead  count  sum_absolute_error
    0      13      2.4200
    1      21      5.3700
    2      27      7.9800
    3      46      7.3300
    4      90     28.9700
    5     104     42.0100
    6     104     29.5000
    7      79     34.2600
    8     145     37.0800

Subtract those from a later reading and the remainder is the raw band
over the same days the corrected band has been accumulating since its
reset. Then the two MAEs describe one stretch of weather and can be put
beside each other.

    select lead_bucket, count, round(sum_absolute_error, 4)
    from verification
    where quantity = 'precip_rate' and band = 6
      and station = 'ISTOCK877'
    order by lead_bucket;

**It needs a few days at the long leads**, where the counts move
slowest, and it needs nobody to delete or bump precipitation in the
meantime -- either would reset the raw band's totals and make the
subtraction silently wrong rather than obviously so. If that happens the
snapshot is void and this entry should say so.

Worth it because the alternative is waiting for the raw band's fortnight
of history to be outweighed, which is weeks, and because it costs one
table written down before it is needed -- which is the same reason sec
16.97.6's baseline existed to be useful.

**Re-read 2026-10-23: identical to the snapshot, row for row.** Nothing
has been scored on the desktop since: its newest observation is from
2026-09-10, because the applet there has not been run to feed it -- the
phone's archive is the live one. So the comparison is still waiting and
the snapshot still holds: nothing reset the totals. One thing did write
to that archive, recorded so it is not mistaken for data later: 757
pending forecasts issued 2026-10-22 20:57:59-20:58:01 UTC, by the
applet's window opened by mistake for a few minutes (sec 15.13). They
were genuine forecasts, and were deleted on the holder's instruction
the same day -- exactly those 757, the whole of `forecast_pending`, with
the observation, verification and station counts unchanged (3813, 120,
10) and the integrity check clean.

### 16.120.6 One table, so a misspelling cannot happen rather than be caught

The quantity names were written twice: in `quantity_name`, which decides
what is STORED, and in the epochs list, which decides what a bump DOES.
A name in the second that did not match the first took the fallback
silently -- so the bump would do nothing, rows would keep arriving under
the old epoch, and the score it was meant to restart would go on
accumulating. `grill` was already missing from one of them when this was
found (sec 16.120.4).

**A runtime check for that divergence was considered and dropped.** It
would have to compare the list against `quantity_name`'s answers and
warn -- and there is no way to make it fail, because the table it
inspects is not reachable from a test. That is the untested guard
`evidence.md` distrusts: it would sit there looking like protection, and
the first time it mattered would be the first time anybody learned
whether it worked.

One table needs no check. `quantity_name` indexes it and
`bbq_scoring_epoch` searches it, so the fallback can only be reached by
a genuinely new quantity, which is what it is for.

**What it does NOT fix, stated in the code as well**: nothing detects a
rule change, so bumping still depends on somebody remembering. This
removes the second way to get it wrong, not the first.

Checked against the archive rather than the suite alone, because every
stored row is keyed by one of these strings and the refactor changed how
they are produced: 120 verification rows in the table, 120 printed by
`--history`, and per quantity 29, 30, 31 and 30 both ways.

## 16.123 A headless suite that offscreen did not make headless

**Reported through this tree's inbox 2026-10-08 from hembygd, confirmed
here 2026-10-19, and it was live rather than theoretical.**

`QT_QPA_PLATFORMTHEME` names a plugin loaded SEPARATELY from the QPA
platform, and it opens a display of its own whatever the platform is. So
`qputenv("QT_QPA_PLATFORM", "offscreen")` does exactly what it says and
the process still dies on a machine with no display, as soon as anything
exports a theme -- which a GTK desktop does by default.

**Measured across the whole suite rather than taken on report**, by
running all thirteen built test binaries twice, once with the variable
unset and once with `QT_QPA_PLATFORMTHEME=gtk3`, both with `DISPLAY`,
`WAYLAND_DISPLAY` and `QT_QPA_PLATFORM` cleared:

    eleven binaries          pass, pass
    test_view                pass, FAIL  Gtk-WARNING: cannot open display
    test_window              pass, FAIL  Gtk-WARNING: cannot open display

**The two that fail are exactly the two that set `offscreen`**, which is
the finding rather than a coincidence: they are the GUI tests, the line
is doing its job, and the theme plugin goes round it. Both plugins are
installed here -- `libqgtk3.so` and `libqtlxqt.so` -- and the fix is
verified against both.

**`qunsetenv("QT_QPA_PLATFORMTHEME")` beside each `qputenv`**, rather
than in the Makefile. That is this tree's existing shape and it is the
better one for the same reason the comment beside it already gives: the
variables are set BEFORE `QApplication`, in the binary, so somebody
running `./build-test/test_window` by hand is covered and a Makefile
guard would not cover them. Unset rather than set to a value -- there is
no theme plugin worth loading when there is no display, and naming one
would be a second thing to be wrong.

**Why nobody here had seen it.** This machine exports neither
`XDG_CURRENT_DESKTOP` nor `QT_QPA_PLATFORMTHEME`, so the gate passes on
this box and has all along. It fails for a contributor on GNOME or XFCE,
with a message naming GTK rather than their environment, which sends
them at the wrong thing entirely.

**Not found by this tree's own gate, and could not have been.** `make
check` runs the suite in whatever environment it is handed; it cannot
notice a variable it never sets. What found it was somebody else hitting
it in another tree and saying so.


## 16.122 What is open, as of 2026-09-11

Everything below is recorded in its own section; this is a list so that
somebody arriving cold does not have to find them.

**Waiting on the copyright holder:**

- **Sec 16.94.2** -- whether to score every band on the observation's
  whole-degree grid. It would level Weather Underground against
  Open-Meteo, and it changes what every archived number means. Open
  since before today and untouched by the epoch, which says which RULE
  produced a number and nothing about what the number means.
- **Sec 16.120.5** -- what the applet should say in the days after an
  epoch bump, when the current rule has scored nothing and the archive
  is not fresh. Neither existing message is true then. A third one is a
  sentence somebody should decide to add rather than have appear as a
  side effect.

**Waiting on time:**

- **Sec 16.97.10** -- the raw band's precipitation totals were written
  down at 15:54 on 2026-09-11 so that a later reading becomes a
  difference over a known window, which is the only way left to compare
  the corrected band against it after sec 16.97.8's deletion. It needs a
  few days at the long leads. **It is void if anybody deletes or bumps
  precipitation in the meantime**, and this entry should say so when
  that happens. Re-read 2026-10-23: unchanged, because the desktop
  archive has not been fed since 2026-09-10 -- it waits on the desktop
  applet being run, not on days.

**Recorded limits, not gaps to close:**

- An old epoch is kept in the file and readable by nothing in the
  program (sec 16.120); `sqlite3` is the only way to see one.
- `bbq_write_widget_picture`'s two JNI questions cannot be tested here
  (sec 16.119); everything else about the picture now can be.
- `--shot`'s cursor message cannot be reached offline (sec 16.108.2).

## 16.124 OpenSSL was linked for 4 KB pages, and the script could not build from clean

**Reported through this tree's inbox 2026-10-22 from claude-guidelines,
relayed at the copyright holder's request; the instruction was confirmed
with the holder first-hand the same day.** Measured on the debug APK with `readelf
-lW`, taking the LOAD alignment of every `lib/*.so`:

    65 x 0x4000   the Qt libraries and libbbq-predictor_arm64-v8a.so
     2 x 0x1000   libcrypto_3.so, libssl_3.so

**Who it reaches.** Play refuses updates without 16 KB support from
2027-02-01 for an app targeting 35 or above with native code, and this
one targets 36. On a device running 16 KB pages a 4 KB library will not
`dlopen` -- and since TLS is the only thing loaded that way, the applet
would start and draw no graph, failing as "TLS initialization failed",
which sec 11.6 shows reads as everything except an alignment fault.

**Why only OpenSSL.** NDK r27 (27.2.12479018, the one the kit names)
links at 4 KB unless told otherwise; r28 defaults to 16 KB. Qt's kit was
built aligned, so the only libraries affected were the two
`tool/build-openssl-android.sh` links itself. The fix is Google's own
remedy for r27, `-Wl,-z,max-page-size=16384 -Wl,-z,common-page-size=16384`,
passed to `Configure`, which takes `-Wl` options as linker flags and puts
them in the generated `LDFLAGS` -- confirmed in the Makefile it wrote.

**The script now refuses a library below 16 KB**, read from the file
with `llvm-readelf` rather than trusted from the flags, and it fails as
well on a library showing no LOAD segment, so it cannot pass by having
read nothing. Positive control: run against the old libraries it
named all eight segments at 0x1000.

**The rebuild found a second fault, older than this one.** From a clean
tree the script had never worked: `make libcrypto_3.so` does not depend
on OpenSSL's generated headers -- those hang off `build_libs` -- so every
object failed on a missing `openssl/opensslv.h`. It had only ever run in
a source tree that an earlier build had already prepared, which is the
stale-state trap sec 11.5 keeps finding. A `make build_generated` step
now comes first.

**Verified from the artifact.** apt now serves 3.5.7 (`3.5.6` before).
Built from clean with the script, both libraries read 4 x 0x4000, libssl
needs `libcrypto_3.so`, and the size check holds. `make android` then
produced an APK whose 67 libraries carry 205 LOAD segments, every one
0x4000. The copies in the APK differ from `deps/` only because Gradle
strips their debug symbols. `make android-play-check` reads the same
property from a release bundle when one is built.

**On the phone, the same day** (SM-F926B, installed with `make
android-install`): both libraries pulled back from the package's
extracted library directory read 4 x 0x4000, and the probe of sec
11.6.1 reported

    supportsSsl        yes
    found at runtime   OpenSSL 3.5.7 9 Jun 2026
    active backend     openssl
    0 of 6 failed      wunderground, met.no and open-meteo over HTTPS

and a normal launch logged `libssl_3.so` loading with no TLS error.
**What this does not show is the 16 KB case itself**: this phone runs
4 KB pages (`getconf PAGE_SIZE` is 4096), so it proves the realigned
libraries still work, not that they load on a 16 KB device. That needs
a 16 KB emulator image or such a phone, and the readelf result is the
evidence until then.

The package id on the device is `se.vibes.bbq_predictor`, underscore,
where sec 0 states `se.vibes.bbq-predictor` -- an Android package name
cannot carry a hyphen. Worth knowing before typing it into `run-as` or
`dumpsys`, where the hyphenated form silently matches nothing.

## 16.125 A hair under freezing read "-0"

`QString::number(-0.3, 'f', 0)` is "-0", and -0.04 to one place is
"-0.0": Qt keeps the sign of a value that rounds to nought. Measured
with Qt 6.8 before anything changed. So between -0.5 and 0 the tray
icon said "-0". So did the home-screen widget, whose reading is the
tray's label, and so did the graph's axis label whenever its padded low
end fell there. The tooltip, the readout and `--fetch-once` said "-0.0"
just under. Around freezing is ordinary weather where this applet is
used.

`bbq_format_temperature` in `src/model/units.cpp` formats a temperature
and drops the sign when every digit is nought. All five places that
print one use it. Rain, chance and wind cannot be negative and keep
their own formatting. The unit test asserts both sides of the rounding.
A second test asserts the wiring, through the tray label that also
feeds the widget. Reverting only the tray to `QString::number` fails
that test with "-0".

## 16.126 The widget's number was drawn and never said

The home-screen widget is one image, and its whole content is the
current temperature painted into it. The image's description was the
layout's fixed "Temperature and rain forecast graph". So TalkBack named
the kind of picture and never said the number a glance would have given
anybody. Its users are the people who need the screen described to
them, so for them the widget said nothing at all.

The render now writes the reading as text, `widget-reading.txt` beside
`widget.png`, after the picture lands, so a reading never describes an
older picture. With no reading, the tray's "--", it removes the file.
`GraphWidget` reads it and sets the description to "12 degrees now.
Temperature and rain forecast graph". Without the file, the layout's
description stands. The name is agreed between the two sides in the
same way the picture's already was. The age line is a TextView of its
own, which TalkBack reads already.

The C++ half is tested on the desktop: the reading is written, "--"
removes it, and with the write sabotaged the test fails. The Java half
is only built, not seen on a device: `make android` compiled it, and the
APK's dex and resources carry the file name and the new string.
**Heard on the Fold, 2026-10-29:** TalkBack on the cover-screen widget
said "7 degrees now, temperature and rain forecast graph" (sec 16.131).

## 16.127 The graph told a screen reader nothing

Found by following sec 16.126 from the widget into the window. The only
accessibility code here was the factory working around the slider
crash (sec 11.6), and nothing set an accessible name or description. The
graph is painted, so to Orca on the desktop or TalkBack on a phone it
was an unnamed widget with nothing in it. The readout says exactly what
a reading is, but only in pixels, and only while a pointer hovers,
which a reader who cannot see the screen does not do.

The graph is named "Forecast graph". Each paint sets its description to
the reading nearest now: "Now: 14:00, 15.0 C, 8 km/h, hourly". While a
readout is parked, its reading is added as well. It is set only when it
changes, since every change is an event to any listening screen reader.
The fields come from one function, which the on-screen readout row uses
too, so the two cannot disagree.

Tested off the device: the name, now's reading, the cursor's added and
"No forecast near now in view" for a view weeks away. With the
description never set, the test fails, and the readout's existing tests
pass on the shared fields. Not yet heard through Orca or TalkBack.

## 16.128 The labels named nothing for a screen reader

Same lens as sec 16.127, on the window's controls. Six labels
("Station:", "Interpolation:", "Rounding:", "Steady scale:", "Layout:",
"Theme:") sat beside their controls and were linked to none. So a
screen reader announced "combo box, Auto" with nothing to say what it
chose, and the slider as a bare number. Each label is now its control's
buddy. That also gives the label's shortcut a control to focus.

**What Qt does with a buddy is platform-shaped, and the first test was
wrong about it.** It asked for the combo box's accessible NAME to start
with "Theme" and got "Auto". On Unix, which includes Android, Qt gives a
combo box its current text as its name and carries the label as a
LABELLED-BY relation, which is how AT-SPI hands it to Orca. So the test
asks the accessibility layer for that relation on each control, and
counts a buddy on every label ending in a colon. With the buddy line
removed, it fails ("Station: is labelled by []"). Whether TalkBack reads
the relation, rather than only the name, is not established here.

## 16.129 The readout, by keyboard

Sec 16.127 made the graph say the reading at now, and at the readout
while one is parked. Only a pointer could park one, though, so a reader
with a keyboard heard now and nothing else, and most readers with a
screen reader use a keyboard. The graph takes focus by Tab now.

- **Left and Right** step the readout to the previous or next real
  sample, which is what it snaps to anyway.
- **The first press** starts from now's column, so Right reads the
  first sample at or after now and Left the last one before it.
- **Escape** puts the readout away.

Which columns hold a sample is known only to a paint, so each paint
records them, with now's column, for the key handler. Moving the
readout repaints, and the description follows.

Tested: Right, Right again, Left back to the first, Escape clears, and
the description gains and loses "At the cursor". Starting from the
left edge instead of now fails the test, as does ignoring Escape. Not
yet tried with a screen reader.

**Past the last sample in view, the view moves by half a span**, and
the readout keeps the sample it was on, so the next press steps on from
it. Without that, the rest of the forecast was the pointer's alone. The
first version handed the keys back to Qt whenever no sample was in
view, so a stretch with no data left them dead. They now move the view
there too. Each of the three (no move, the readout dropped on a move,
and dead keys with nothing in view) fails its test when sabotaged.

## 16.130 The suite, a year ahead and past 2038

A server fixture rotted on 2026-10-25: its heads carried a fixed
September date, and they went stale the day a rule compared them with
the clock (sec 15.12.1). So the whole suite was run with the clock
moved, to find any other test that only passes today.

Not through `make`, whose files would be dated ahead and then wrongly
taken as current. Built normally, then each test binary run as `make
test` runs it, under `faketime -f +400d` and then `+4500d`, which lands
in February 2039, past the signed 32-bit end of January 2038. A
two-line Qt program confirmed the fake clock reaches
`QDateTime::currentDateTimeUtc()`: 2026-10-26 read as 2027-11-30.

Both runs: 22 binaries, 371 test functions passed, none failed. No test
depends on today's date, and nothing the suite exercises breaks on the
2038 boundary.

**And the local zone, 2026-10-26.** The same 371 passed under
`TZ=America/St_Johns` (-3:30) and `TZ=Pacific/Chatham` (+13:45), and
under `Europe/Stockholm` across last night's change from summer time.
That last one needed two attempts to be true. The first started an hour
before the change. The second started two minutes before it, but
the suite takes about 26 seconds, so it never reached the change
either; the probe printed every binary starting before it. The run
that counts started ten seconds before 01:00 UTC and logged each
binary's span. `test_feed_server` ran from 02:59:56 summer time to
02:00:04 winter time, the five before it ran entirely in summer time,
and the sixteen after it in winter time. A Qt probe confirmed each zone
and the offset reached `QDateTime`. Give the start as a relative
`faketime -f -Ns` offset rather than a local time: 02:00 to 03:00 local
happened twice that night.

**A locale run proves nothing here, and why.** It passed under
`LC_ALL=sv_SE.UTF-8` and `ar_EG.UTF-8`, after a probe showed Qt's
number formatting following them ("1,5", Arabic digits). But no source
reads the locale: numbers go through `QString::number`, which always
writes a point, and day names through `QDateTime::toString` with a
format, which Qt 6 runs in the C locale. So "Mon 14" and "17.9 C" are
the same everywhere by construction, and the run could not fail. It is
worth repeating only once something calls `QLocale`. Worth re-running when a test gains a fixed timestamp
compared with the clock:

    for b in build-test/test_*; do
        BBQ_APP_BINARY=$PWD/build/bbq-predictor \
        BBQ_PUBLISH_BINARY=$PWD/build/publish/bbq-predictor-publish \
        QT_QPA_PLATFORM=offscreen timeout 300 faketime -f +400d "$b"
    done

## 16.131 Where things stand, 2026-11-15

Superseded by sec 16.134; kept for what it says about the widget, the
background fetch and the questions still open.

What the next session should know, as of d800d04. Folded for the
wind-down of 2026-11-19; the inbox is empty and recorded (sec 17.8).

**New since 2026-11-04:**

- **The regional band** (sec 2.10.5, d800d04): a native quarter-hourly
  model's own forecast where one reaches the point (HRRR, AROME,
  ICON-D2), for about 2.5 days, above WU's hourly. It was seen live at
  Berlin and Denver. This station is outside all three, so nothing
  changes here. Not yet seen on a device or through the publisher.
- **Graph settings follow the default until chosen** (sec 3.11.7,
  3aca22b). `--interp` and `--smooth` no longer write the config.
- **Other stations are pinned from a list** (sec 12.18.2, eb8082d).
- **A new VERSION reaches the binaries** (sec 5.4, c86c41a): a qmake
  argument stamp and a generated `bbq_version.h`.
- **Android build directories record their Qt kit** (sec 11.15,
  08ac162) and clean themselves when it changes. Never write a rule for
  a `kit.source`: one recursed to about 16,000 processes.

**Waiting on the holder:** ~~the publisher's public key~~, built in
since 2026-11-24 (sec 15.12.7). And two linked decisions: whether to score
temperature on whole degrees (sec 16.94.2), and what the applet says
after a scoring epoch bump (sec 16.120.5). If the first is yes, the
second becomes real at once. A third question rides on them: sec 7.1
calls the grilling thresholds one cook's answers, but they are not a
setting. The archive scores verdicts with the same policy
(`history.cpp`), so a user's thresholds would change what archived
scores mean. The likely shape is a display-only setting, with the
archive keeping the defaults, and it is the holder's.

**The phone's background fetch works on the emulator** (sec 17.7,
34bdcbb, 2026-11-02). A periodic job loads Qt in `:fetch`, fetches and
redraws the widget with no notification. It ran forced and, once, on
the scheduler's own timing. **Not yet on the Fold**, where One UI's
battery rules are the likeliest to defer it. That needs the holder to
install the arm64 build, open the app once, place the widget, and leave
the app closed for half an hour. The job's report is
`adb shell run-as se.vibes.bbq_predictor cat files/fetch.log`.

**The applet reads its own publisher when told to** (sec 16.38.3,
9b9bbef). `server_hosts` is the route list now: local daemon first,
then vibes.se. Together with `server/public_key`, it is all a
self-hoster needs.

**Graph steadiness, seen on the Fold 2026-10-29** with 150552e: pinch
sticks to the fingers, the flicker at now and the rain chance jitter
are gone, and panning and the edges hold steady (sec 3.18, 3.11.4.3,
13.1.2). `--sweep` measures the jitter if it is ever reported again.

**Testing on the emulator, learned 2026-11-02.** The x86_64 build needs
`tool/build-openssl-android.sh x86_64` (NDK 27.2 from the SDK) or it has
no TLS. `adb root` works on the Galaxy_Nexus_API_33 image and reads
`/data/anr`. Force-stopping the app also cancels its job; use `am kill`
from the home screen instead. A widget is placed by long-pressing the
home screen, choosing Widgets, and dragging with `input draganddrop`.

**Nothing waits on situ** since 2026-10-29: vendored at 714ac3c, whose
framing passes the fuzz case, now on by default (sec 15.12.3). The
reader still calls neither `framed()` nor `required()`.

**Seen on the Fold (SM-F926B, API 35), 2026-10-29,** with a build of
4a3f1ad: the axis-label skip ("Thu 29" clear of "11 C"), a readout
parked at the right edge sitting below "10 mm/h" and "100% rain" (sec
16.85.2, 16.85.3), and the widget's own `widget.png`, with its "6"
clear at the top. Its midnight was at the left edge, so that name was
skipped under "11 C" rather than under the reading. `widget-reading.txt`
held "6".

Folded, the widget itself showed on the cover screen's second page
with its reading, "7" by then, clear at the top centre of the graph.

**The widget's spoken description, heard 2026-10-29** (sec 16.126):
TalkBack on the cover screen's widget said "7 degrees now, temperature
and rain forecast graph", heard by the holder. No tool here could read
it: `uiautomator dump` takes no display argument and saw only System UI
on the cover screen, and TalkBack does not log what it speaks. And the graph's description, keyboard readout
and label relations (sec 16.127 to 16.129): `uiautomator` sees only
three of the app's nodes, even with TalkBack on, so Qt's accessibility
tree is not readable that way. Hearing it with TalkBack is the test
left.

**Artifacts, 2026-11-24:** the debs are 0.1.0-10, built from c73f801
plus its changelog (suite 404 passed, lintian silent): the publisher's
key built in, the empty index that lets a quiet station be served, the
derived coordinate the station corrects (sec 15.12.7, 2.6.7.6), and the
kept stations (sec 15.14.1). The vibes.se host runs 0.1.0-9, which
lacks the last. The APKs were
rebuilt from aef1ded for arm64-v8a and x86_64; a build of the same day
without the key launched on an API 34 emulator without a crash. Rebuild only when
asked. `make check-boot` now needs `HULL=` here,
since hull is not on `PATH`.

**Measured and clean, so not to repeat blind:** the suite a year ahead,
past 2038, in half- and quarter-hour zones and across a clock change
(sec 16.130). A locale run proves nothing here until code reads
`QLocale`.


## 16.132 The providers' readers, fuzzed

The publisher runs the providers' response readers for stations that
strangers named through the demand list (sec 15.14), in the process that
holds the signing key, and nothing fuzzed them. `make fuzz-providers`
does now. It feeds JSON to all nine readers (Weather Underground,
Open-Meteo, MET), seeded from the reader tests' own responses, with a
dictionary of the fields they read. Beyond ASan and UBSan it holds two
things every caller relies on: every number is finite, and no sample
covers a negative span.

It found four faults within minutes, each fixed by discarding a band
the way an unparseable timestamp already did:

- **Starts out of order, or repeated,** in the WU forecast reader and in
  MET's. Each span is the distance to the next start, so a start out of
  order gave a sample covering time backwards, which the composite and
  the graph took as it came, and a repeated one a sample covering none.
  Neither reader sorted, and no forecast band has been seen to arrive
  unsorted, so a band whose times do not strictly ascend is discarded
  rather than repaired. The observed reader sorts and keeps doing so;
  sec 2.6.2 records one endpoint that answers newest-first.
- **A span too long for the duration field**, two ascending starts
  centuries apart: the cast to `int` wrapped negative. Malformed, and
  discarded, in `fill_durations` and MET's loop.
- **An epoch outside qint64**, 1.3e72, cast straight to an integer,
  which is undefined. `epoch_from` takes 0 to 1e11 s (1970 to about
  5100), narrower than the type so that spans, differences of epochs,
  cannot overflow either. All four WU sites use it.
- **MET's wind, 1e308 m/s**, overflowed the conversion to km/h. An
  infinite wind is no reading, so the field stays missing.

One claim in the first draft was false: that a repeated timestamp
archived an infinite rain rate. `bbq_rate_from_accumulation` returns no
value for a span of nought, so the rain was dropped, not infinite. It
was corrected before commit, from reading that function rather than
reasoning about it.

Measured after the fixes: 1,976,168 inputs in 300 s, clean, and all four
saved crash inputs pass. Each fix, removed in turn under `make test`,
fails its unit test in `test_reader` or `test_providers`.

## 16.133 TalkBack gets nothing from the app on the Fold

Found 2026-10-29 by the holder, with TalkBack on and the app in front:
nothing in bbq-predictor is spoken, neither the graph nor any control.
The home-screen widget is spoken correctly (sec 16.126), because it is
a launcher view, not Qt. So on this phone the app itself is unusable
with a screen reader. The graph's description (sec 16.127), its
keyboard readout (sec 16.129) and the label buddies (sec 16.128) are
built and tested on the desktop, and reach nobody here.

**Measured:** Fold (SM-F926B, API 35), Qt 6.12.0, a build of 4a3f1ad.
- `uiautomator dump` sees 3 of the app's nodes with no service on, the
  same 3 with Samsung's Assistant Menu on, and 0 with TalkBack on, the
  app started fresh under it.
- Qt logs "Android platform integration is not ready, accessibility
  activation deferred." once at start. Qt's own source
  (`qandroidplatformintegration.cpp`, `customEvent`) re-applies the
  stored state when the integration comes up, so the deferral is
  expected and is not, by itself, the fault.
- The APK carries `QtAccessibilityDelegate` and its listeners, so the
  bridge is built in. `bbq_install_accessibility_workaround` only
  installs a factory for sliders and progress bars and switches nothing
  off.

**It was this app's, and a one-line fault.** A minimal Qt Widgets app,
with a label and a button, built with the same kit, exposed both under
TalkBack, and to `uiautomator` with no service at all, where
bbq-predictor showed its three containers. bbq-predictor's own factory
added to the minimal app changed nothing, and the two manifests' tags
were identical. A temporary probe in the real app showed the focus
window and its accessibility root with four children, so the tree
existed. Qt's source showed what stood between the tree and the
phone:
- Java asks Qt for a node's children through `runInObjectContext`,
  and only while `m_accessibilityContext` exists; otherwise every list
  comes back empty.
- That context is created in `setRootObject`, and Qt calls
  `QAccessible::setRootObject(qApp)` in exactly one place,
  `QGuiApplication::exec()`.
- `8edc558` (2026-09-07) moved the application into a
  `std::unique_ptr<QCoreApplication>` so diagnostics could run without
  a display. `exec()` is static, so `app->exec()` named
  `QCoreApplication::exec()` through the pointer's type, and Qt never
  set a root.

The fix enters the loop through `QApplication::exec()` when the
program draws. On the Fold the app then exposed 29 nodes instead of 3.
The graph read "Forecast graph, Now: Thu 02:00, 6.6 C, 0.0 mm/h, 0%,
9 km/h, extended", every control appeared, and the slider was named
"Steady scale:" through its buddy, its node built without an abort.
Heard the same night: the holder, with TalkBack on, reports the app
reading the graph.

**A drop-down said its value and not what it set**, "Akima" with no
"Interpolation": Qt names a combo box by its current text on every
Unix, and Android's bridge does not read the labelled-by relation that
Orca does. The bridge speaks the name, then ", " and the description,
so on Android each labelled drop-down now takes its label, colon
dropped, as its description (`bbq_describe_by_label`, 0f70add; since
2026-12-24 `qtkit_combo_box` does it itself, as it is shown). Only on
Android, since Orca would hear the label twice. Checked on the API 33
emulator rather than the phone, per the holder's rule of 2026-10-29:
"Akima, Interpolation", "30 min, Rounding", "Auto, Layout", "Auto,
Theme". On a fresh install the station box reads "Station:, Station":
its text is empty, so Qt falls back to naming it from its buddy, and the
description repeats the word. That lasts until a station is set.

**Measured 2026-12-21, on a private AT-SPI bus under Xvfb:** the desktop
does expose it all, 68 nodes, the graph with its reading and each
drop-down with its label. Two faults showed. The slider had no name:
since 3aca22b it shares a box with its "Default" button, and Qt looks for
a label only among a control's siblings, so it is named outright now. The
other is sec 15.16's "Never updated".

**No automated test catches this.** The accessibility tests query a
widget's interface directly and never need the root, which is why they
passed throughout; the root is set only in `main`'s event loop.

**What the fix switches back on.** Qt's accessibility has been dark
since 8edc558, so the API 29 abort of sec 11.6 could not happen in that
time, and the protections against it (the drop-down below API 33, the
factory for scroll bars) have not met it since. They are in place, and
the factory is still unverified on a device (sec 9.2).


## 16.134 Where things stand, 2026-11-25

Folded for a wind-down and reboot. As of cfe31e9.

**The vibes.se server is live** on dl180g6-01, running 0.1.0-10:
`BBQ_STATION=IJOHAN69`, `BBQ_GEOCODE=59.297,18.093`, and six kept
Stockholm stations (sec 15.14.1). vibes.se forwards 7227 to it; 443 is
closed there. Every file it serves verifies under the key built into
the applet (sec 15.12.7), checked from this machine through the public
address, which loops back through the router: access from outside the
LAN is not yet proved. The desktop applet with no server configured
reached it and drew the forecast. ISTOCK877 has been silent since
2026-10-28; its archive (the Fold's and this machine's, merged) was
imported on the server. Other people's stations still expire after two
weeks without a request; the holder's are kept by `BBQ_KEEP_STATIONS`.

**Landed 2026-11-24:** the publisher's key built in (aa822a2);
`BBQ_GEOCODE` (aa822a2); an empty index so a quiet station is served
(aef1ded); a derived coordinate the station corrects (ced3ae8, sec
2.6.7.6); kept stations (c73f801); fmake's version header (554d179);
PNG icons and `setDesktopFileName` (2af07cd). Debs up to 0.1.0-10 are
in `build/deb`. The holder's own `make deb` of 2026-11-25 finished at
11:57 and rebuilt them under the same version, 0.1.0-10, now carrying
the six PNG icons; the server package on -01 is the earlier build of
that number, which differs only in the applet's icons.

**The Fold** runs the aef1ded build since 2026-11-24 21:41, station
IJOHAN69, its data kept. It has not yet done a round from the server or
scheduled its background job, because it was asleep when launched.
**Next** (answered 2026-12-11 in sec 16.138: the path works from the
internet, and the app reached vibes.se over mobile data at 19:00:50): the holder opens the app on mobile data for a minute; then
read its archive over adb (`run-as se.vibes.bbq_predictor`) for
`head/IJOHAN69` in `server_state` and rows in `server_month`. That is
the proof of access from the internet, and it schedules the widget's
background fetch.

**Open for the holder:** whole-degree scoring and the scoring epoch
(sec 16.94.2, 16.120.5) -- configurable grilling thresholds, asked
with them, are settled: built display-only and kept (sec 7.6); the
Fold's background fetch over half an hour; the API 29 slider on the
Note 9 with a service on (sec 9.2); `hull tag -d` of the two
`bbq-boot-*` images (sec 15.12.5), refused to this session; and
nothing about `VERSION` any more: 0.10 since 2026-12-11, versionCode
10000 and up, by the guidelines' *Version numbers*.

**Built since, 2026-12-10:** bbq-predictor in a terminal, through qtty,
with a graphics view and a text view (sec 4.4).


## 16.135 A finger's readout was 34 pixels left of the finger

Found 2026-12-10 by reading `mouseMoveEvent` against `paintEvent`, not
reported. On a phone the axis labels are drawn inside the plot, so the
plot starts at x = 0 (sec 10.5), while `bbq_metrics` still holds the
34-pixel margin it had before. The pointer's column was counted from the
metric, so every touch parked the readout 34 logical pixels to the left,
and the first 34 pixels of the screen cleared it. On the desktop the two
numbers are equal, which is where it was always tried.

The column is counted from `m_plot`, the rectangle the last paint used,
as the wheel, the drag and the pinch already did.
`the_readout_sits_under_the_pointer_on_both_layouts` read 66 for 100 on
the mobile layout before the change.

## 16.136 The widget said its age only when something drew it

Found 2026-12-11 by asking what else stood still with the job of sec
17.10. The age line is worked out when the widget is drawn, and a fresh
picture has none. The next drawing comes from the next fetch, and the
job wants a network: on a phone with none, the last reading stood as the
present one, unmarked, until the phone was online again. That is what
`GraphWidget`'s own comment calls worse than no widget.

Every update now leaves an alarm for when the age has something new to
say: twenty minutes after the picture was drawn, then after a quarter of
its age again, ten minutes at least. It does not wake the phone, since
an age matters only to somebody looking, and it needs no permission, as
it is not exact. Android may take ten minutes over it, so the line comes
twenty to thirty minutes after the picture.

Seen on an API 33 emulator, offline and with its clock moved on: "32 min
old" over the last picture, and the next alarm ten minutes later.

**An alarm was not enough, and the Fold showed it the same night.** Its
power saving is on and stays on (`mSettingBatterySaverEnabledSticky`),
and Android then held the alarm back for as long as that lasts, along
with the network the fetch needs. So the time the picture was drawn now
stands on the widget always, "Mon 20:40", in the bottom right corner the
graph leaves empty. It needs nobody to count it. The age joins it, in
yellow, when Android lets the widget be drawn again.

## 16.137 The background fetch drew the widget at a third of its pixels

Read off the Fold 2026-12-11: the picture its background fetch had left
was 337 by 208 pixels, and the open applet's is 885 by 546 (sec 16.33.1).
The picture is drawn at the graph's device pixel ratio, and the fetch
runs with no activity, so Qt gives it a screen at 1. The launcher then
enlarged it 2.6 times, and every label on it was soft -- nearly always,
since nearly every picture comes from the fetch.

Android is asked for the density instead, `getDisplayMetrics().density`,
and the larger of the two is used. Seen on the API 33 emulator: 272 by
462 before, and at 2.625 times that after, the labels sharp.

## 16.138 vibes.se answers from the internet, and the Fold reaches it on mobile data

Measured 2026-12-11 with the holder's word ("open on mobile data"), the
Fold running 0.80. It answers sec 16.134's **Next**, in two halves.

**The path works.** With the phone's Wi-Fi off by a script run on the
phone (`svc wifi disable`, then on again 90 s later), its route was
`rmnet_data0`, and `nc vibes.se 7227` from its shell connected; a
capture on dl180g6-01 (`tcpdump` of SYNs to 7227, no payload) saw it
arrive from 90.129.212.225, a carrier's address, through the router's
forward. Port 443 is refused, as sec 16.134 said. From the LAN,
vibes.se:7227 connects too.

**The app never used it on cellular.** Started fresh twice on mobile
data, it opened no connection to 7227 (the same capture, and a socket
watch before it). Android's own record says why: `dumpsys connectivity`
shows the app's uid unblocked on the cellular network one second after
start, then `BLOCKED ... on netId 141: 80` five seconds later, while in
front, and `c0` after. In Android 15's reasons 0x80 is OEM_DENY and 0x40
APP_BACKGROUND: Samsung's per-app rule cut the app off mobile data. The
shell's connection was not subject to it. Which of the phone's settings
does it -- the app's "Allow mobile data" or its battery mode,
Restricted, which sec 17.11's note already asks the holder to lift -- is
not shown by the dump, and is the holder's to change: Settings, Apps,
bbq-predictor, Mobile data, and Battery, Unrestricted.

**Nothing in the app was at fault**, and its server state was healthy
throughout (last success 17:49:28 on Wi-Fi, no outage). But it could not
tell "the phone forbids me mobile data" from "no network", so on cellular
it said what it says with no network at all, and a stale graph with a
request's error is all a user would see. Decided from the aims (a graph
that is old must not look healthy, sec 2.4, and must say why where it
can): after a failed fetch the status line asks Android, and where the
app's network is BLOCKED it says the phone does not let the app use
mobile data, and where that is allowed. `getActiveNetworkInfo()`'s
BLOCKED is the question: deprecated, and the one place Android tells the
asking app, since `getActiveNetwork()` answers a blocked app with null,
the same as no network. Asked only after a failure, never to guess one.

**Corrected the same evening, and answered.** 0x80 is not about mobile
data: at 19:08 the app, in the background, was `BLOCKED ... c0` on the
Wi-Fi network (netId 148) as well, so Samsung's rule bars the app from
the network whenever it is not in front, whatever the network. The 17:53
reading above, "while in front", rested on `am start`; with the screen
off that likely did not bring the app up (a screenshot from the next run
showed the home screen). So what kept the app off cellular is not shown
by these runs. **The holder then allowed the app mobile data and ran the
test by hand**: Wi-Fi off, the app opened, Wi-Fi on. The app's server
state records a success at 19:00:50, and Wi-Fi came back as a new
network at 19:03:14 (`created=18:03:14Z`), so the app reached vibes.se
over mobile data. What it does not show is that no other Wi-Fi network
was up at 19:00:50; the holder switching Wi-Fi off is the rest of it.
f518924's message is right only where Android says BLOCKED for the app
in front; a background block reads the same and is no fault.

**Do not turn a phone's Wi-Fi off from a script on the phone.** The
third such run, 2026-12-11 18:06 (`nohup sh -c "svc wifi disable; ...;
sleep 60; screencap ...; svc wifi enable" &`), took its 60-second sleep
in about nine minutes: the screenshot is stamped 18:16, and the phone
stayed off the LAN until the holder turned Wi-Fi on by hand. Likeliest,
the backgrounded shell was frozen while the screen was off; the log
does not say. With the network gone there is no way to reach the phone
and undo it. Ask the holder to switch networks instead, and capture on
dl180g6-01 meanwhile.

## 16.139 The station list was filled again under an open drop-down

`refresh_station_list` emptied the box and filled it afresh whenever
discovery answered or a pin changed. With the list open, or a finger on
it, the row under the finger was another station's by the time it was
let go of (qtkit's *Lists*, measured there). Since qtkit 9bbd7fc it asks
`qtkit_refill`, which fills at once or, while the box is pressed or a
menu, list or sheet is open, once when that is over; the fill describes
the entries and `qtkit_fill_combo` leaves the box alone where they are
the ones it holds. The bold of a pinned row is set after, on every row,
since the fill reuses rows.

`qtkit_fill_combo` alone was not enough here: it declines an open list
and expects a program that looks again in a few seconds, and this one
looks only when discovery or a pin says so. Tried with the wait taken
out, `the_station_list_is_not_filled_while_it_is_open` failed with the
new station never listed.

## 16.140 Settings, from the power note, left the app behind

The power note's Settings button (sec 17.11) opened the app's page in
Android's settings as a task of its own, so Back from it went to the
home screen rather than to the app. It now asks
`qtkit_open_android_page(this_program)`, which opens the page over the
activity and falls back to the nearest page a phone has; `openSettings`
in GraphWidget.java is gone. qtkit tested Back from such a page on its
phones (its 6258be8, a395475). Here it was built for Android and the app
started on a hull phone; the button was not pressed there, the note
needing a widget on the home screen, which a hull phone cannot be given
without a launcher being driven by hand.

## 16.141 A wheel over the controls changed a setting

The controls scroll (sec 10.8), and a combo box or a slider takes a notch
of the wheel by changing its value, focused or not. Scrolling the panel
with the pointer over Interpolation chose another method and saved it;
over the steadiness slider it moved the scale. `qtkit_wheel_to_page`
(qtkit 9bbd7fc) gives the wheel to the page wherever one scrolls round
the control, on the controls and on the grilling dialog's form; where
nothing scrolls the control keeps it. A mouse, the keyboard and a finger
set them as before. `the_wheel_over_the_controls_changes_no_setting`
failed without it, the method moved one row down.

## 16.142 The verdict changed without a screen reader saying so

The line over the graph is the app's answer, and it is written again
whenever a band lands: a window found, gone, or scored anew. A label
tells no screen reader its words changed, so somebody who hears the
screen learned of a new verdict only by going back to it.
`qtkit_announce_changes` (qtkit 9bbd7fc) says its words once they have
stood still for 400 ms, and only where the line can be seen: in graph
only mode, hidden, it says nothing. The record note is part of the
line, so a score that moves is heard too. How often that is while the
app is open was not measured; heard after each round that changes the
line is taken as right, as somebody watching sees it then. `the_verdict_is_said_when_it_changes` heard nothing without
it.

## 16.143 A finger's scroll bar made the grilling dialog a pixel too wide

qtkit 52cc439 gives a scroll bar a finger's width under touch, 20 px at
twice the text, so that it can be held. The grilling dialog's form
asked for its widest row plus that bar, and its widest row was a label
that did not wrap, "Wind that does no harm" at 319 px: 361 in a 360 px
phone window, which `text_twice_the_size_is_cut_nowhere` caught. The
row labels wrap now, and the widest thing in the form is a drop-down.
Letting the drop-downs shrink was tried first and changed nothing, as
none of them was the widest.
