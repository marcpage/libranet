# Libranet Python Implementation Plan — News App

Version 0.1 • December 2026

---

## 1. Purpose

This document plans a news application, shipped with the node at `/news`.
People post news, or links to articles on the web, and each person reads
the posts as a feed ordered for them. A person votes a post up, to see
more like it, or down, to see fewer. The feed favors what those who vote
as the person does have voted up, the sites and the people whose posts the
person votes up, and the words of the posts they vote up, and disfavors
the same for what they vote down. A post may say where it is about, and a
person where they are, and the nearer a post, the higher it is. A post has
comments, which reply to it or to each other.

It is the first shipped application whose content is public and shared
among people who need not know each other. Every post, vote, and comment
is a drop signed by whoever made it, and anyone can read it, as anyone can
read what a person says of themselves, or whom they trust. Only what the
person's votes have taught the page, and where they are, is kept for them
alone.

Every step below comes from an issue in the GitHub **News app** milestone.
Issue #474 asks for this plan, and #475 for the application it plans,
which this plan splits into a step each, with an issue to be made for each
(§4). Every issue in the milestone is either a step or accounted for in §4.
The milestone is not a numbered phase: it adds one application, and can be
built alongside any phase.

Nothing here changes the node. Every endpoint the application uses is one
the mail and directory applications use already: signing in, searching a
drop by its target, reading what is signed, making a signed drop,
encrypting for a person and opening what is, and reading and changing
trust. Everything the feed is ordered by
is worked out on the page, from drops anyone can read, so that the node
stays the building blocks the applications are made of. The only Python it
changes is the list of applications shipped, and its tests.

## 2. What It Adds

Five steps, none yet built:

- **The news application, and posting.** Posts placed by the day, for the
  whole network, read as a feed, newest first. Posts from those the person
  distrusts are hidden, and each poster can be trusted or distrusted from
  the feed. A browser elsewhere reads, but does not post. Step 172.
- **A post opened, and its comments.** A post on a page of its own, by a
  link anyone can open, with its comments, threaded. Step 173.
- **Voting, and what votes teach.** Votes up and down, public and signed,
  and the feed ordered for the person by the sites, posters, and words of
  the posts they vote on. Step 174.
- **Those who vote alike.** The feed favoring what those who vote as the
  person does vote up, and those the person trusts counted as voting alike
  until their votes say otherwise. Step 175.
- **Places.** A post's place and the person's, chosen from a list of the
  world's cities carried in the page, or from the browser's own location,
  and the nearer posts higher. Step 176.

## 3. How to Read the Steps Below

The conventions of [Music App](Music%20App.md) §3 carry over. In addition:

- **Step numbers stay stable**, and new steps take the next free number.
  [Photos App](Photos%20App.md) ends at Step 171, the highest assigned, so
  this plan starts at Step 172.
- **Settled with the user** is what was asked and answered before this
  plan was written. **My calls, not yet reviewed** are what this plan chose
  without asking, to be reviewed before the step is built.
- **Change sets.** The page is HTML and script, not Python, so the limit
  CLAUDE.md sets on new Python does not bind it. Even so, each step is one
  change set that can be reviewed on its own, but for Step 172, which goes
  in as two.
- **Testing.** As for the other applications, the page has no automated
  tests: each step is checked by hand, in at least Safari and one other
  browser, signed in on a local client, with each other person in a
  browser context of their own. The Python Step 172 changes is tested
  in `python/tests/test_applications_packaged.py`, which each later step
  extends for the drops it adds, and every change set passes the checks of
  [Phase 3](../../python/docs/plans/Phase%203.md) §3.
- **Times and days** are in UTC, as for mail. A day's drop names it as
  Known Drops §2.1 says, such as `news:2026/12/23`.

---

## Step 172 — The News Application, and Posting

**Issue:** to be made (§4), from #475. **Depends on:** Phase 3 Steps 67 to
74; Phase 4 Steps 78 to 82, 89; Phase 5 Steps 97, 100, 106.

Settled with the user:

- **A new application**, named **News**, and served at `/news`.
- **A post is news, or a link to an article on the web.**
- **One drop per day, for the whole network.** Every post of a day is
  placed at that day's drop, wherever it is about, and every reader reads
  every post of the days they read. A post's place only orders the feed
  (Step 176). It never limits what is read.
- **Those the person distrusts are hidden.** Posts from anyone whose trust
  score is below 0 are not shown. Each poster can be trusted or distrusted
  from the feed, as from the directory.
- **A browser elsewhere reads only.** A browser that is not on the node's
  own machine, a phone's say, reads the feed and the comments, but neither
  posts, votes, nor comments, since the node signs as a person only for a
  browser on its own machine (HttpApi §11.5).
- **Not in this release:** editing or removing a post, a picture with a
  post, and hiding a word, a site, or a poster other than by votes and
  distrust.

What is to be built:

- `SHIPPED_APPLICATIONS` (`applications/packaged.py`) gains
  `"news": "news"`, and the docstrings of `packaged.py` and
  `applications/__init__.py` name it. The page is
  `applications/news/index.html`, one self-contained document, as every
  shipped page is. The root application links to it as it does to every
  application (HttpApi §13.4). `python/tests/test_applications_packaged.py`
  checks that the node ships it, that it is built from its directory, that
  it reaches nothing beyond the node, that it calls only endpoints the node
  serves, and that it places posts at the drop this plan names, as it
  checks the mail page.
- **A post** is a drop signed by its poster, placed with
  `POST /data/signed` at `news:{year}/{month}/{day}`, the day it is posted,
  not encrypted:

  ```json
  {"title": "Library opens on Main Street",
   "link": "https://example.com/news/library",
   "text": "The new branch opens Saturday at 10.",
   "created": "2026-12-23T14:03:22Z"}
  ```

  - `title` is required: one line, 1 to 300 characters once trimmed.
  - `link` is optional: an absolute `http:` or `https:` address of at most
    2,000 characters.
  - `text` is optional: at most 20,000 characters.
  - `created` is when it was posted, to the second.
  - `place` is added by Step 176. A reader passes over any member it does
    not know.

  A post's id is its drop's id. Its **site** is its link's host, in lower
  case, with a leading `www.` dropped, so that `https://www.Example.com/a`
  is `example.com`. A post with no link has no site.
- **Reading a day.** The page searches the day's drop with
  `GET /data/drop/{target}`, and reads each result with
  `GET /data/signed/{id}`, as the mail page reads a day. It passes over
  what is not a post: content that does not check, is not shaped as above,
  is dated more than 5 minutes ahead of the browser's clock, or is dated
  more than a day from the day of the drop it was found at. It says how
  many it passed over, as the mail page does. A result not held yet is
  remembered, and read again on Refresh.
- **The days read.** The feed opens on today, the two days before it, and
  the coming day, should a poster's clock be ahead. **Older** reads one
  more day before the oldest read. **Refresh** reads again from the day
  before the last one read through the coming one, as the mail page does.
- **The feed.** Each post in a row: its title, linking to its link, or, for
  a post with no link, to the post itself (Step 173); its site, after the
  title, in grey; its poster's name, with their trust mark, linking to
  `/directory/?id={id}`; and how long ago it was posted, with the time
  itself on hover. Newest first, until Step 174 adds the person's own
  order. A post's text is shown when the post is opened (Step 173), not in
  the feed.
- **Names and trust marks** are read and shown as the mail page shows a
  sender's: the name from what the poster says of themselves, at
  `user:{id}` (App Developer Guide §6.14), and the mark from the person's
  scores (`GET /data/trust`), read again every few seconds until they are
  complete (App Developer Guide §6.17).
- **Hiding the distrusted.** A post whose poster's score is below 0 is not
  listed. The page says how many it hides, with **Show**, which lists them,
  dimmed, until the page is read again.
- **Trust and Distrust.** Each poster's name has a menu: **Trust**,
  **Distrust**, and **Neither**, by `PUT` and `DELETE`
  `/data/trust/{id}` (HttpApi §11.7), and **Open in the directory**. The
  person's own posts have none. A change reads the scores again, and the
  feed hides or shows that poster's posts at once.
- **Posting** (**Post**, an icon in the upper right corner) asks for a
  title, a link, and text. The page places the post, and opens it once it
  is placed. A link the feed holds already, compared without its fragment,
  is said to be posted already, with a link to that post, and is posted
  again only if the person asks.
- **Text** is shown as plain text, with a blank line between paragraphs,
  and `http:` and `https:` addresses in it made links. Nothing in a post
  is read as HTML.
- **Links leave the node** in a new tab, with `rel="noopener noreferrer"`,
  so that the article's site learns neither the node's address nor the
  post.
- **Who may do what.** The page asks `GET /data/client` and
  `GET /data/session`:
  - signed in on a local client, the person posts, and changes their trust;
  - on a local client no one is signed in on, the page reads only, and says
    that a person signs in on the home page;
  - signed in with a fallback password before the fallback takes over, the
    page reads only, and says why;
  - on a browser elsewhere, the page reads only, and says that posting,
    voting, and commenting are done on the node's own machine. With no
    scores to read, it hides no one and shows no marks.
- **Keys**: the arrow keys move through the posts, and Home and End to the
  first and the last; Enter opens the post chosen (Step 173), and `L` its
  link; `N` posts; `R` refreshes; and `?` or `/` shows the keys.
- **Documents.** The README gains *Read the news*, beside *Read your mail*.
  The App Developer Guide §9 names the application. Known Drops gains
  `news:{year}/{month}/{day}`.

My calls, not yet reviewed:

- **The page starts as a copy of the mail page**, about 3,300 lines, since
  it signs a person in, reads signed drops by the day with Older and
  Refresh, reads names and trust marks, places signed drops, and reads and
  merges a person's encrypted versions (Step 174), all as the news page
  does. So this step goes in as two change sets: first the mail page
  copied to `applications/news/` as it is, with the application registered
  and its tests; then the changes posts make, whose diff shows only those.
- **Light, or dark as the system is set**, as the mail page is.
- **Bits.** A post is placed matching at least 24 bits, searched for 1
  second, as a person's versions are. The bits do not order the feed.
- **Three days, and the coming one.** A news feed is read daily, and a
  post older than two days is seldom news. Each day read is one search, as
  for mail, which moved from hours to days so that opening it searches
  less.
- **Read again once, on its own.** A search answers at once with what the
  node holds, and starts a search of its peers (HttpApi §6). So the page
  reads the days again once, 10 seconds after it opens, and says what that
  found.
- **A post is opened once placed**, as an album is once imported, so that
  its link can be copied (Step 173). Until Step 173 is built, it is shown
  at the top of the feed.
- **The same link posted again** is allowed, once asked, since a story can
  be news again.
- **Hidden, not passed over.** A distrusted poster's posts are counted and
  can be shown, so that a person can see what distrust hides, and undo it.

**Testable in isolation:** checked by hand, signed in on a local client as
two people: posts with a link, with text, and with both, placed and read by
the other; a link posted twice; what is not a post placed at the day's
drop with `POST /data/drop`, and a post dated a day ahead, passed over and
counted; Older and Refresh; a poster distrusted, their posts hidden and
shown, and trusted again; a local client no one is signed in on, a
fallback session, and a browser elsewhere, each reading only; and every
key.

**Checked while it is built:**

- **How long a day takes to read.** A day of 2,000 posts, made on a node of
  its own, is read cold, each post a request, to see that it is quick
  enough. If not, the user is asked before the plan changes (§6).

---

## Step 173 — A Post Opened, and Its Comments

**Issue:** to be made (§4), from #475. **Depends on:** Step 172.

Settled with the user:

- **Articles can have comments**, which reply to the post, or to another
  comment, and are shown threaded, each under what it replies to.
- **Comments are not voted on.**
- **A post is opened by a link**, `/news/?post={id}`, so that it can be
  shared.

What is to be built:

- **A post opened.** `/news/?post={id}` shows the post alone: its title,
  linking to its link; its site; its poster, with their mark and menu; when
  it was posted; and its text. Then its comments, and **Back** to the feed.
  The page reads the post with `GET /data/signed/{id}`, whatever day it was
  posted, and says so if it is not a post, or not held yet. **Comments**,
  on each post in the feed, or Enter, opens it, and the browser's Back
  returns to the feed where it was.
- **Copy link** copies the post's address as this browser reaches the
  node. **Open a post**, an icon in the upper right corner, takes a post's
  id, or any such address, from any node, and opens the post at this node.
- **A comment** is a drop signed by whoever comments, placed with
  `POST /data/signed` at `news comments:{post}`, where `{post}` is the
  post's id, whole, not encrypted:

  ```json
  {"post": "sha256/…",
   "parent": "sha256/…",
   "text": "Is the parking lot open too?",
   "created": "2026-12-23T15:10:04Z"}
  ```

  - `post` is the post's id, as the drop's target names it.
  - `parent` is the id of the comment it replies to, and is left out of a
    comment on the post itself.
  - `text` is 1 to 10,000 characters once trimmed, shown as a post's text
    is.
- **Reading the comments.** The page searches `news comments:{post}`, and
  reads each result. It passes over what is not a comment on this post:
  content that does not check, is not shaped as above, names another post,
  or is dated more than 5 minutes ahead of the browser's clock, and says
  how many it passed over.
- **Threaded.** Each comment is shown under the comment it replies to,
  indented, and the comments on the post at the top level, oldest first at
  each level. A reply to a comment not found is shown at the top level,
  saying that it replies to a comment not found.
- **The distrusted.** A comment from anyone the person distrusts is shown
  as *A comment from someone you distrust*, with **Show**, and its replies
  stay under it.
- **Commenting.** A box under the post comments on it, and **Reply**, under
  each comment, opens a box under that comment. Each is offered only to a
  person who may post (Step 172). The comment is shown once placed.
- **Refresh**, on a post opened, reads its comments again.
- **Keys**, on a post opened: Escape or Backspace goes back to the feed;
  `L` opens the post's link; `C` comments; and `?` or `/` shows the keys.
- **Documents.** Known Drops gains `news comments:{post}`, and §2.1
  `{post}`, a post's id, whole.

My calls, not yet reviewed:

- **One drop for each post's comments**, rather than by the day as posts
  are, so that a post opened from a link months old finds its comments in
  one search.
- **No count of comments in the feed.** Counting each post's comments
  would be a search for every post listed, every time the feed is read, and
  each search starts a search of the node's peers. The feed shows
  **Comments** on each post, which opens it.
- **Bits.** A comment is placed matching at least 24 bits, searched for 1
  second, as a post is.
- **Comments are not edited or removed**, as posts are not.

**Testable in isolation:** checked by hand, signed in as two people: a post
opened from the feed, from a copied address, and from an id, at a second
node; a post not held yet, and an id that is no post; comments and replies,
three deep, by both people, shown threaded and oldest first; a reply to a
comment not found; what is not a comment, and a comment naming another
post, placed at the drop and passed over; a distrusted commenter's comment
hidden and shown; a browser elsewhere reading the comments, and offered no
box; and every key.

---

## Step 174 — Voting, and What Votes Teach

**Issue:** to be made (§4), from #475. **Depends on:** Step 173.

Settled with the user:

- **A vote up means more like this, and a vote down fewer.**
- **Votes are public, and signed.** Each vote is a drop signed by its
  voter, so that those who vote alike can be found (Step 175). Anyone can
  see who voted what.
- **A post's sources are its site and its poster, each.** The person's
  votes teach the page which sites and which posters they favor, apart.
  Voting down a link a poster spammed lowers both.
- **The words of a post** teach the page too, as the milestone asks.

What is to be built:

- **Voting.** ▲ and ▼ beside each post, in the feed and on a post opened.
  The person's vote is shown filled. Choosing it again takes it back. Each
  is offered only to a person who may post (Step 172).
- **A vote** is a drop signed by its voter, placed with `POST /data/signed`
  at `news votes:{year}/{month}/{day}`, the day it is cast, not encrypted:

  ```json
  {"post": "sha256/…", "vote": 1, "created": "2026-12-23T16:00:41Z"}
  ```

  `vote` is `1` up, `-1` down, and `0` taken back. A voter's vote on a post
  is their newest: the latest `created`, and of two the same, the one whose
  drop's id comes first.
- **What the person's votes teach is kept for them alone**, at the drop
  `news profile:{id}`, in versions each signed by them and encrypted for
  them, as a music library is (Known Drops §3.17):

  ```json
  {"votes": {"sha256/<post>": {"vote": 1, "site": "example.com",
                               "poster": "sha256/…",
                               "words": ["library", "opens", "main", "street"],
                               "created": "2026-12-23T16:00:41Z"}},
   "changed": "2026-12-23T16:00:44Z"}
  ```

  Each vote keeps the post's site and poster, and its words, so that what
  it teaches is worked out without reading the post again. Each change
  places a version, and shuns the versions read, which it replaces.
  Versions made apart, on two nodes say, are merged as they are read: each
  post's vote at its latest `created`. It follows the person from node to
  node.
- **A post's words** are those of its title and its text, in lower case,
  split at anything that is not a letter or a digit, leaving out words of
  fewer than 3 characters, and those all digits. Each is kept once, the
  title's first, at most 50.
- **What votes teach.** For each site, poster, and word, the page counts
  the person's votes up `u` and down `d` among the posts holding it, and
  its weight is `(u - d) / (u + d + 2)`, less the same of all the person's
  votes, so that a word in every post, such as `the`, weighs nothing. A
  post's **site** and **poster** each weigh what theirs do, or nothing. Its
  **words** weigh the mean of those of its words found in at least 2 posts
  the person voted on, or nothing. Each is between −1 and 1.
- **Two orders.** **For you**, and **Newest**, chosen in the upper right
  corner. For you orders the feed by:

  ```text
  score = recency × 4^taste
  recency = 0.5^(hours since posted / 24)
  taste = (2 × alike + site + poster + words) / 5
  ```

  `alike` is 0 until Step 175. So taste moves a post up or down by at most
  two days' worth of age: a post the person's votes favor wholly is listed
  as if posted two days later. Newest orders by when each was posted.
- **A post voted down** is dimmed, and listed after every other, in either
  order.
- **Keys**: `U` votes the post chosen up, and `D` down.
- **The browser remembers** the order chosen, as `news.order`, in
  `localStorage`.
- **Documents.** Known Drops gains `news votes:{year}/{month}/{day}` and
  `news profile:{id}`.

My calls, not yet reviewed:

- **Votes by the day they are cast**, not by post, so that the votes of the
  posts in the feed are read in one search a day (Step 175), as the posts
  are. A vote on a post three days old is at today's drop.
- **Votes placed after a pause.** A vote is placed 3 seconds after the
  person last changed it, so that a change of mind places one drop, not
  several, and the profile once for the votes cast together, as the mail
  page writes its marks.
- **Votes said to be public once.** The first time a person votes, the page
  says that anyone can see how they voted, and the browser remembers that
  it said so, as `news.votesPublicSaid`.
- **At most 2,000 votes are kept**, the newest, so that the profile, with
  each vote's words, stays a few hundred kilobytes compressed, within an
  object. Older votes stop teaching, as a person's tastes change.
- **The weights are worked out each time the feed is ordered**, from the
  votes kept, not kept themselves, so that a vote taken back or merged
  from another node teaches as it should.
- **The constants**, 24 hours, 4, 2, and 5, are named at the top of the
  page, to be tuned once people use it (§6).
- **No counts of votes are shown.** The feed orders by what votes teach
  the person, not by how many votes a post has.
- **Bits.** A vote and a version of the profile are each placed matching at
  least 24 bits, searched for 1 second.

**Testable in isolation:** checked by hand, signed in as two people: votes
up, down, and taken back, in the feed and on a post opened; a change of
mind within 3 seconds placing one vote; the profile read again after a
reload, and on a second node; versions made apart, merged; a site, a
poster, and a word voted up and down, and the feed ordered by each; a word
in every post weighing nothing; For you and Newest; and the note that
votes are public, said once.

---

## Step 175 — Those Who Vote Alike

**Issue:** to be made (§4), from #475. **Depends on:** Step 174.

Settled with the user:

- **Those who vote as the person does** are found, and the feed favors the
  posts they vote up, and disfavors those they vote down.
- **Those the person trusts count as voting alike**, until enough votes
  both cast say otherwise.
- **The distrusted are not counted.** Votes from anyone whose score is
  below 0 count for nothing.

What is to be built:

- **Reading votes.** The page reads the votes of today, the 13 days before
  it, and the coming day, at `news votes:{year}/{month}/{day}`, as it reads
  posts, and passes over what is not a vote, as Step 172 does what is not
  a post. It keeps each voter's newest vote on each post. Refresh reads
  votes again, as it reads posts again.
- **How alike.** For each voter other than the person, among the posts
  both have voted on, the page counts those they voted the same way `a`,
  and the other way `d`, and a voter is as alike as:

  ```text
  alike(voter) = (a - d + 2 × trust) / (a + d + 2)
  ```

  `trust` is the voter's score, if above 0, at most 1, and 0 otherwise. So
  a voter the person trusts starts as if they had voted alike twice, and
  every vote both cast moves them from there. A voter whose score is below
  0 is not counted.
- **What those alike vote.** A post's `alike` is the votes on it of every
  voter counted, each by how alike they are, over how much they weigh in
  all:

  ```text
  alike(post) = Σ alike(voter) × vote / (Σ |alike(voter) × vote| + 1)
  ```

  It is between −1 and 1, and enters the person's taste as Step 174 gives
  it, weighing twice what each of a site, a poster, and words does.
- **The browser keeps each vote it reads**, by its drop's id, in
  IndexedDB, since a drop's content never changes, so that the next read
  opens only votes it has not seen. Votes of days no longer read are let
  go.
- **Days before yesterday are searched again at most once an hour**, as
  their votes seldom change.

My calls, not yet reviewed:

- **Two weeks of others' votes.** The person's own votes reach back as far
  as the 2,000 kept, but others' are read for two weeks, so that opening
  the feed is 15 searches of votes, and the votes of two weeks to open
  the first time. Only voters seen in that time are found alike.
- **Worked out each time**, not kept, so that nothing about others is
  stored, and a vote taken back counts as taken back.
- **The person's own votes are not counted** in `alike`: what they teach is
  Step 174's.
- **The trust prior of 2 votes**, named at the top of the page with the
  other constants, to be tuned (§6).
- **No reason is shown** for where a post is in the feed (§6).

**Testable in isolation:** checked by hand, signed in as three people: two
who vote alike, and one who votes the other way, each voting on the same
posts; a post only the alike voter voted up moving up the first person's
feed, and one the other voted up not; a trusted voter with no votes in
common counted as alike, and then, voting the other way, less so; a
distrusted voter not counted; a reload reading only the votes not seen
before; and votes made for the purpose at a day two weeks back, read, and
at one older, not.

**Checked while it is built:**

- **What two weeks of votes costs.** Votes made for the purpose, 1,000 a
  day for 14 days, on a node of its own, are read cold, and again warm, to
  see that each is quick enough. If not, the days read are fewer, and the
  user is told.

---

## Step 176 — Places

**Issue:** to be made (§4), from #475. **Depends on:** Step 174.

Settled with the user:

- **A post may give its place**, and **a person the place they are
  interested in**. Posts nearer it are listed higher than those further
  away.
- **A place is chosen from a list of the world's cities** carried in the
  page, by typing its name, or **from the browser's own location**, where
  the browser gives it.
- **A place only orders the feed.** Every post is read wherever it is
  about (Step 172).

What is to be built:

- **A post's place.** Posting asks for a place too, optional:

  ```json
  {"place": {"latitude": 30.27, "longitude": -97.74,
             "name": "Austin, Texas, United States"}}
  ```

  `latitude` is −90 to 90, `longitude` −180 to 180, and `name` 1 to 100
  characters. A post with a place out of range is passed over.
- **The person's place**, **Place**, an icon in the upper right corner, is
  kept in their profile as `place`, with `changed`, when it was chosen,
  and merged as the profile is, the latest `changed` kept. On a browser
  elsewhere, or with no one signed in, it is kept by the browser, as
  `news.place`, in `localStorage`. Until one is chosen, the page offers
  the latitude and longitude the person gives in what they say of
  themselves (App Developer Guide §6.14), if they give them.
- **The list of cities** is carried in the page: each city's name, its
  region's, its country's, and its latitude and longitude. Typing a name
  lists those matching, ignoring case and accents, the largest first.
- **Use my location** asks the browser, where it offers it: at
  `http://127.0.0.1` or `http://localhost`, a secure context. Elsewhere it
  is not shown. A place found so is named as near the city in the list
  nearest it, as `near Austin, Texas, United States`.
- **Nearer first.** For you multiplies each post's score by its nearness:

  ```text
  nearness = 1 / (1 + kilometres away / 250)
  ```

  A post with no place counts as 250 km away, half as near as one at the
  person's own place. With no place of the person's, every post is as near.
  Newest is not changed.
- **A browser that reads only** orders the feed by recency and nearness,
  from the place it keeps, and offers Newest too.
- **The feed and a post opened** show each post's place, and how far away
  it is: in miles where the browser's language is `en-US`, and kilometres
  otherwise.
- **Keys**: `P` chooses the person's place.
- `python/tests/test_applications_packaged.py` allows the one address
  beyond the node the page names, the credit to the list's source.

My calls, not yet reviewed:

- **The list is Natural Earth's populated places**, not GeoNames', which I
  named when asking. It is public domain, as Libranet is, so the page
  carries it with no license of its own, where GeoNames' cities are CC BY
  4.0. Its 1:10m populated places are about 7,300, every country's capital
  and its larger cities among them, about 250 KB in the page. The page
  still credits it, with a link to `https://www.naturalearthdata.com/`.
- **Written into the page once**, not made at build time, since Natural
  Earth is not in the repository, and the build reaches nothing beyond it.
  The rule against committing what is made from other files is about files
  of the repository. The step's write-up says which release it was taken
  from, and how, so that it can be taken again.
- **Rounded to two places**, about a kilometre, a post's place and the
  person's, so that Use my location gives no one's house.
- **250 km**, named at the top of the page with the other constants, so
  that a post in the person's city is about twice as high as one 250 km
  away, and about eleven times as high as one 2,500 km away.
- **One place for each person.** A second, for home and work say, is not
  planned.

**Testable in isolation:** checked by hand, signed in, and on a browser
elsewhere: posts placed in three cities, and with none, ordered by
nearness from the person's place, and from another; a place chosen by
name, with and without its accents; Use my location at `127.0.0.1`, and not
offered at the machine's own address; the person's place read again on a
second node, and the browser's kept elsewhere; the directory's latitude and
longitude offered; miles and kilometres; and a post placed with
`POST /data/signed` out of range, passed over.

**Checked while it is built:**

- **Whether Safari gives a location** at `http://127.0.0.1`, as Chrome
  does.
- **The page's size.** With the list, the page is about 250 KB larger, and
  is loaded on a phone to see that it is quick enough.

---

## 4. Issues in the Milestone

Every issue in the **News app** milestone, by number, and where it went.
The issues marked *to be made* are to be made from #475, one for each step,
and this table then given their numbers.

| Issue | Asks for | Step |
| --- | --- | --- |
| #474 | Defining the news application | None: this plan |
| #475 | Creating the news application, split into the issues below | 172 to 176 |
| *to be made* | The news application, and posting | 172 |
| *to be made* | A post opened, and its comments | 173 |
| *to be made* | Voting, and what votes teach | 174 |
| *to be made* | Those who vote alike | 175 |
| *to be made* | Places | 176 |

## 5. Suggested Build Order

| Order | Steps | Why here |
| --- | --- | --- |
| 1 | 172 | Every other step adds to it, and it shows how long a day of posts takes to read. |
| 2 | 173 | A post with text is read only once opened, and a vote is best cast having read it. |
| 3 | 174 | Step 175 compares the person's votes with others', and needs them kept. |
| 4 | 175 | The milestone's main way of ordering, and the costliest to read. |
| 5 | 176 | Needs only Step 174's order, and could come before Step 175. |

## 6. Open Items Not Yet Decided

- **A browser elsewhere sees the distrusted.** Trust scores are read only
  on the node's own machine (HttpApi §11.7), so a phone's browser hides no
  one, and orders by recency and nearness alone (Steps 172, 176).
- **More posts than a day's drop answers.** A search answers with as many
  ids as fit in 1 MiB, about 27,000 (HttpApi §6.1). A network posting more
  than that a day loses posts from the feed. Placing them by region and
  day, the other way asked about, is the next step if it does (Step 172).
- **What reading costs.** Each post, vote, and comment is a request of its
  own. If a day of posts, or two weeks of votes, is too slow to read
  (Steps 172, 175), the page reads fewer, or the node offers a way to read
  many signed drops at once, which would be a change to the node.
- **Identities are cheap.** Anyone can make identities that vote as a
  person does, to gain weight in their feed. Distrust, and the trust prior,
  are the only defense planned (Step 175).
- **The constants** of the order, and of nearness, are guesses, to be tuned
  once people vote (Steps 174, 175, 176).
- **Why a post is where it is**, such as *voted up by 3 who vote as you
  do*, is not shown (Step 175).
- **Votes are public.** Whether to offer a way to vote that does not say
  who voted, should people want one (Step 174).
- **Something unlawful posted** can be hidden by distrusting its poster,
  and shunned by an operator on their own node (HttpApi §5.5), but not
  taken back by its poster, since posts are not removed (Step 172).
- **Not asked, and not planned:** editing or removing a post or a comment,
  a picture with a post, hiding a word, a site, or a poster by hand, votes
  on comments, counts of comments in the feed, telling a person of replies,
  more than one place for a person, and keeping posts offline.
