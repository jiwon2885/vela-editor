# Final Cut Pro Behavioral Reference Spec (clean-room)

Status: research draft v1. Compiled 2026-12-07.
Audience: engineers building an independent, cross-platform editor with a "magnetic" timeline.

## 0. Ground rules for this document

- **Clean-room.** Everything here comes from public documentation (Apple's Final Cut Pro User Guide, Apple's FCPXML reference and DTD, Apple release notes) and reputable third-party write-ups (fcp.cafe). No Apple code, UI artwork, icons, or wording is to be copied into the product. Short quotes below are for citation only. Product UI copy, iconography and layout must be our own.
- **Behavior, not implementation.** FCP internals are unknown. Section 1.0 sketches a data model that *reproduces* the documented behavior. It is our inference.
- **Evidence tags** (used throughout):
  - **[D]** documented in the cited public source.
  - **[I]** inference: commonly observed, or derived from documented rules. Not stated verbatim in a cited source. Verify before treating it as a hard requirement. Where FCP's behavior is genuinely unknown, the text says **[I — UNVERIFIED]** and gives a recommended product behavior.
- **Version context.** The current Apple guide (as of Dec 2026) is for Final Cut Pro 13.0 (released 2026-11-18). FCP 13.0 updated FCPXML to 1.15 [D, release notes]. Shortcut tables were taken from the current keyboard-shortcut page.

### Primary sources (abbreviations used below)

| Tag | Source |
|---|---|
| UG-connect | https://support.apple.com/guide/final-cut-pro/connect-clips-ver7a77ef9e/mac |
| UG-magnetic | https://support.apple.com/guide/final-cut-pro/verb8fcfc133/mac (intro to adding/arranging clips, magnetic timeline, Position tool) |
| UG-arrange | https://support.apple.com/guide/final-cut-pro/arrange-clips-in-the-timeline-verc147f195/mac |
| UG-insert | https://support.apple.com/guide/final-cut-pro/insert-clips-ver4e2eff6/mac |
| UG-append | https://support.apple.com/guide/final-cut-pro/append-clips-to-your-project-ver7a77f584/mac |
| UG-overwrite | https://support.apple.com/guide/final-cut-pro/overwrite-clips-ver4e30026/mac |
| UG-replace | https://support.apple.com/guide/final-cut-pro/replace-clips-ver4e2fcf0/mac |
| UG-3pt | https://support.apple.com/guide/final-cut-pro/intro-to-three-point-editing-ver549f2208/mac |
| UG-delete | https://support.apple.com/guide/final-cut-pro/verc5d34129/mac |
| UG-storylines | https://support.apple.com/guide/final-cut-pro/add-storylines-ver8e3f1748/mac |
| UG-compound | https://support.apple.com/guide/final-cut-pro/create-compound-clips-verca9e8d33/mac |
| UG-trim-intro | https://support.apple.com/guide/final-cut-pro/intro-to-trimming-ver1632d3c8/mac |
| UG-extend | https://support.apple.com/guide/final-cut-pro/extend-or-shorten-clips-ver9847ec25/mac |
| UG-roll | https://support.apple.com/guide/final-cut-pro/make-roll-edits-ver1632d9ae/mac |
| UG-slip | https://support.apple.com/guide/final-cut-pro/make-slip-edits-ver1632d8e4/mac |
| UG-slide | https://support.apple.com/guide/final-cut-pro/make-slide-edits-ver1632caff/mac |
| UG-blade | https://support.apple.com/guide/final-cut-pro/cut-clips-in-two-ver4e30479/mac |
| UG-range | https://support.apple.com/guide/final-cut-pro/select-ranges-ver28cca92/mac |
| UG-snap | https://support.apple.com/guide/final-cut-pro/snap-to-items-in-the-timeline-ver9f7888dc3/mac |
| UG-skim | https://support.apple.com/guide/final-cut-pro/skim-media-vere9ba3609/mac |
| UG-play | https://support.apple.com/guide/final-cut-pro/play-media-ver90ba4ef0/mac |
| UG-split | https://support.apple.com/guide/final-cut-pro/create-split-edits-ver1632d82c/mac |
| UG-audio | https://support.apple.com/guide/final-cut-pro/ver549f212d/mac (expand/detach audio, audio components) |
| UG-roles | https://support.apple.com/guide/final-cut-pro/intro-to-roles-verb71cbcbe/mac |
| UG-markers | https://support.apple.com/guide/final-cut-pro/add-and-remove-markers-verf3fd3b5c/mac |
| UG-keywords | https://support.apple.com/guide/final-cut-pro/add-keywords-ver68416335/mac |
| UG-ratings | https://support.apple.com/guide/final-cut-pro/rate-clips-ver30ccd91f/mac |
| UG-libraries | https://support.apple.com/guide/final-cut-pro/intro-to-libraries-ver26ccfda0/mac |
| UG-project | https://support.apple.com/guide/final-cut-pro/create-a-new-project-verdb79783e/mac |
| UG-keyframes | https://support.apple.com/guide/final-cut-pro/intro-to-video-keyframing-ver8e3f2325/mac |
| UG-transform | https://support.apple.com/guide/final-cut-pro/resize-move-and-rotate-clips-verfc8a4713/mac |
| UG-crop | https://support.apple.com/guide/final-cut-pro/crop-clips-verb8e5db98/mac |
| UG-blend | https://support.apple.com/guide/final-cut-pro/intro-to-blend-modes-vera85320379/mac |
| UG-colorboard | https://support.apple.com/guide/final-cut-pro/use-the-color-board-effect-ver45fa311f/mac |
| UG-colorwheels | https://support.apple.com/guide/final-cut-pro/use-the-color-wheels-effect-verd5e1fdffd/mac |
| UG-colorcurves | https://support.apple.com/guide/final-cut-pro/use-the-color-curves-effect-verf87ca7b62/mac |
| UG-trans-intro | https://support.apple.com/guide/final-cut-pro/intro-to-transitions-ver2833f6b2/mac |
| UG-trans-how | https://support.apple.com/guide/final-cut-pro/ver761c7150/mac (how transitions are created) |
| UG-trans-add | https://support.apple.com/guide/final-cut-pro/add-transitions-and-fades-ver761c7432/mac |
| UG-titles | https://support.apple.com/guide/final-cut-pro/intro-to-titles-ver4e3354c/mac |
| UG-proxy | https://support.apple.com/guide/final-cut-pro/create-optimized-and-proxy-files-verb8e5f6fd/mac |
| UG-bgrender | https://support.apple.com/guide/final-cut-pro/background-rendering-ver717f3ca3/mac |
| UG-renderfiles | https://support.apple.com/guide/final-cut-pro/manage-render-files-ver68a8c250/mac |
| UG-share | https://support.apple.com/guide/final-cut-pro/intro-to-sharing-projects-ver9d10063a/mac |
| UG-interface | https://support.apple.com/guide/final-cut-pro/final-cut-pro-interface-ver92bd100a/mac |
| UG-index | https://support.apple.com/guide/final-cut-pro/view-your-project-in-the-timeline-index-ver4e30596/mac |
| UG-keys | https://support.apple.com/guide/final-cut-pro/ver90ba5929/mac (keyboard shortcuts) |
| RN | https://support.apple.com/102825 (Final Cut Pro release notes) |
| X-ref | https://developer.apple.com/documentation/professional-video-applications/fcpxml-reference |
| X-dtd | https://developer.apple.com/documentation/professional-video-applications/document-type-definition (DTD 1.10, full text) |
| X-timing | https://developer.apple.com/documentation/professional-video-applications/timing-attributes |
| X-story | https://developer.apple.com/documentation/professional-video-applications/story-elements |
| X-create | https://developer.apple.com/documentation/professional-video-applications/creating-fcpxml-documents |
| X-describe | https://developer.apple.com/documentation/professional-video-applications/describing-final-cut-pro-items-in-fcpxml |
| CAFE | https://fcp.cafe/developers/fcpxml/ |

---

## 1. Magnetic timeline

### 1.0 Implied model (our inference, for implementation) [I]

The documented behaviors below are all reproduced by this model:

```
Project
 └─ Sequence (format: frame rate, size; tcStart)
     └─ PrimaryStoryline : Storyline
Storyline   = ordered list of StoryItems, packed end-to-end with no holes and no overlaps.
              Transitions are the only allowed overlap.
              position(item[i]) = storyline.origin + Σ duration(item[0..i-1]) − Σ transition overlaps
StoryItem   = Clip | GapClip | CompoundClip(ref) | Multicam | Audition | Title | Generator
Each StoryItem has:
   sourceStart (FCPXML "start"): first visible frame of its local/source timeline
   duration
   anchored[] : ConnectedItem   (clips or whole storylines attached to this item)
ConnectedItem:
   lane ≠ 0  (+ above / − below the parent storyline)
   anchorTime: a time on the PARENT's local timeline (parent.sourceStart-based)
   connectionPoint: a frame inside the connected item (default: its first frame)
   item: Clip | Storyline (a "connected/secondary storyline")
```

Timeline (project) time of a connected item's first frame, assuming the default connection point:

`T(child) = position(parent) + (anchorTime − parent.sourceStart)`

This is the FCPXML rule. The anchored element's `offset` is expressed in the parent's local time, and `start` defines that local timeline [D, X-timing, X-dtd]. See §11.

Consequence: a connected clip is pinned to a *media frame* of its parent, not to a project time. Any operation that moves the parent's media in project time also moves the child by the same amount.

### 1.1 Primary storyline

- The primary storyline is the main sequence of clips. It is the foundation that other clips connect to [D, UG-connect].
- It is **magnetic**. "When you insert, trim, or move clips in the primary storyline, surrounding clips automatically move out of the way or snap together to avoid unwanted gaps and collisions" [D, UG-magnetic].
- When you move a clip in the primary storyline, all of its connected clips move with it [D, UG-magnetic].
- In FCPXML, a `spine` is "a container for elements ordered serially in time. Only one story element is active at a given time, except when a transition is present" [D, X-dtd].
- **Invariant for implementation [I]:** the primary storyline always starts at project time = sequence start (tcStart). It has no holes. Empty time is always represented by an explicit **gap clip**.

### 1.2 Gap clips

- A gap clip is "an empty place in the timeline that you can use to preserve timing and save a spot for a clip you plan to add later" [D, UG-magnetic]. It plays as blank (black) video and silent audio [D, UG-insert: Insert Gap inserts "blank video, silent audio"].
- Insert Gap: **Option-W** inserts a gap clip at the skimmer or playhead [D, UG-insert, UG-keys]. Default gap duration is 3 seconds [I — UNVERIFIED; the default duration is not documented in the sources read].
- Gap clips are created automatically:
  - by the Position tool: a move leaves a gap clip at the old location [D, UG-magnetic];
  - by Replace with Gap (**Shift-Delete**) [D, UG-delete];
  - by Lift from Storyline (**Option-Command-Up Arrow**): "Lift the selection from the storyline and connect it to the resulting gap clips" [D, UG-keys];
  - by connecting a clip in an empty timeline: "a gap clip is first added to the primary storyline" [D, UG-connect];
  - when you create a storyline from non-contiguous connected clips: "Final Cut Pro inserts a gap clip to fill the space between the clips" [D, UG-storylines].
- Gap clips can carry connected clips. "When you replace a clip with a gap clip, any connected clips are attached to the resulting gap clip" [D, UG-delete]. In FCPXML a `gap` may contain anchored items, but "Gaps cannot be anchored to other objects" [D, X-dtd]. So a gap is valid only *inside* a storyline, never as a connected item.
- Gap clips are trimmable and deletable like other clips. Deleting a gap (Select tool) ripples the timeline closed [I].

### 1.3 Select tool (A) vs Position tool (P)

| Aspect | Select tool **A** (default) | Position tool **P** |
|---|---|---|
| Drag a primary-storyline clip horizontally | Clip is removed from its old slot (later clips ripple left to close the hole) and inserted at the drop point (clips after it ripple right). Project duration is unchanged by a pure move [D, UG-arrange: "FCP automatically ripples other clips"] | Clip **overwrites** whatever is at the new location. A **gap clip fills the vacated area**. No rippling [D, UG-magnetic, UG-arrange] |
| Drop target granularity | Edit points between clips. The storyline opens a slot [I] | Any frame. Overwrite starts at the drop frame [I] |
| Drag an edge (trim) | Ripple trim [D, UG-extend] | Extending overwrites the neighbor. Shortening leaves a gap clip. Neighbors never move [I — UNVERIFIED but consistent with "suspends magnetic behavior"] |
| Delete key on a clip | Ripple delete [D, UG-delete] | Recommended: same as Replace with Gap [I — UNVERIFIED; the iPad guide says "To delete gap clips, make sure Position mode is turned off"] |
| Connected clips | Travel with their parent [D] | Travel with their parent. If the parent is overwritten away, see §2.4 [I] |

Other tools: Trim **T**, Range Selection **R**, Blade **B**, Zoom **Z**, Hand **H** [D, UG-keys]. Holding a tool key (for example R or N) switches it on temporarily. Releasing the key reverts [D for R in UG-range and for N in UG-snap; I for the other tools].

### 1.4 Moving clips: exact rules

- Drag horizontally, or use **Option-Left/Right Arrow** (Move Left/Right "in the primary storyline") [D, UG-keys, UG-arrange].
- **Option-Up/Down Arrow** moves selected *connected* clips up or down a lane (Nudge Up/Down) [D, UG-keys].
- Nudge **,** / **.** moves the selection 1 unit (frame). **Shift-,** / **Shift-.** moves 10 units [D, UG-arrange, UG-keys]. For audio edit points, **Option-,** / **Option-.** nudges one *subframe* (Shift adds ×10) and creates a split edit [D, UG-keys].
  - With the Select tool, nudging a **connected** clip moves it in time and re-anchors it [I].
  - With the Select tool, nudging a whole **primary-storyline** clip has no hole to move into: [I — UNVERIFIED]. Recommended: with the Select tool, treat it as a swap/ripple no-op and beep. With the Position tool, do an overwrite-move.
- Numeric move: with clips selected, press **=** (Positive Timecode Entry) or **-** (Negative Timecode Entry), type a duration, then press Return. The same keys move the playhead, move a clip, or trim, "depending on your selection" [D, UG-keys]. Older guides say "Plus (+)". The current table lists the Equal Sign.
- **Option-drag** copies (duplicates) a clip instead of moving it [I; standard Mac convention, and documented for copying transitions in UG-trans-add].
- Primary ↔ connected:
  - Drag a clip out of the primary storyline (up or down) to make it a connected clip. The storyline closes the hole (ripple) [D, UG-arrange].
  - **Lift from Storyline** (Option-Command-Up): the lifted clips become connected clips and **gap clips replace them**. No ripple [D, UG-keys, UG-arrange].
  - **Overwrite to Primary Storyline** (Option-Command-Down): the selected connected clip overwrites the primary storyline at its current time position [D, UG-keys].
  - **Collapse to Connected Storyline** (Shift-Command-Down): groups the selected connected clips or storylines into a connected storyline [D, UG-keys].
- **Toggle Storyline Mode** (**G**, or hold G while dragging) builds storylines when you drag a connected clip so that it abuts another [D, UG-storylines, UG-keys].
- FCP 12.3 added a shortcut to "instantly swap clip positions in the primary storyline" [D, RN]. The key is not in the shortcut table we read.

### 1.5 Deleting

| Operation | Result | Source |
|---|---|---|
| **Delete** on whole clip(s) or a range in the primary storyline | Removed. "Any clips to the right of the selection ripple to close the resulting gap." **Connected clips/storylines of a fully deleted clip are also deleted.** | [D, UG-delete] |
| Delete a **partial range** of a primary clip that includes a connected clip | Range removed with ripple. "The connected items are not deleted but are instead shifted to the closest primary storyline clip." | [D, UG-delete] |
| **Shift-Delete** (Replace with Gap) | Clip becomes a gap of the same duration. No ripple. Connected clips are kept and **attached to the gap clip**. | [D, UG-delete, UG-keys] |
| **Option-Command-Delete** (Delete Selection Only) | "Delete the selection and attach the connected clip or clips to the resulting gap clip" | [D, UG-keys] |
| Hold **`** (grave) + Delete | Deletes the clip "without affecting its connected clips." Connected clips keep their project-time position. | [D, UG-delete] |
| Delete on a **through edit** (selected edit point after a blade) | Joins the two halves. Same as Trim > Join Clips. | [D, UG-blade, UG-keys] |
| Delete in the **browser** | Rejects the clip (rating). It does not delete it. | [D, UG-keys, UG-ratings] |
| Any timeline delete | Source media is untouched. | [D, UG-delete] |

Recommended product behavior for grave + Delete when the connected clips would end up over the closed hole [I]: re-parent each connected clip to whichever primary item lies under its connection point *after* the ripple. Keep its project time, so its anchorTime is recomputed.

### 1.6 Inserting

- Insert (**W**) "places the source clip so that all clips after the insertion point are moved later (or rippled)" [D, UG-insert].
- Edit location: the **skimmer** if it is present in the timeline, otherwise the **playhead** [D, UG-insert]. A range selection, if present, also defines the location (three-point editing) [D, UG-3pt].
- **Mid-clip insert:** the target clip "is cut at the insertion point, and the second half is moved to the end of the newly inserted clip" [D, UG-insert]. Connected clips of the original clip stay with whichever half contains their connection point [I].
- Insert into a selected secondary storyline instead of the primary storyline when that storyline is selected [I, by analogy with UG-append and UG-overwrite, which document "selected storyline"].
- Source media mode controls which components are edited in: **Shift-1** Audio & Video, **Shift-2** Video Only, **Shift-3** Audio Only [D, UG-keys].
- **Paste Insert at Playhead** (Command-V) behaves as an insert of the clipboard. **Paste as Connected** is Option-V [D, UG-keys].

### 1.7 Clip ordering summary for engineers [I]

Primary storyline operations either *ripple* (they change the downstream positions and the total duration) or *don't ripple*:

| Ripple (duration changes) | No ripple (duration constant) |
|---|---|
| Append, Insert, Delete, Select-tool trim (ripple), Replace (when durations differ), Transition with "overlap" option, Paste insert | Overwrite, Replace from Start/End, Replace with Gap, Lift, Position-tool moves/trims, Roll, Slip, Slide, Retime-to-fit replace |

---

## 2. Connected clips

### 2.1 How they attach

- Connect (**Q**): "The first frame of the source selection is connected to the clip in the primary storyline at the playhead or skimmer position" [D, UG-connect].
- Connect Backtimed (**Shift-Q**): "aligning the selection's end point with the skimmer or playhead" [D, UG-keys].
- By default, "video clips are connected above the primary storyline, and audio clips are connected below the primary storyline" [D, UG-connect]. You can also connect by dragging clips "to the gray area above or below the primary storyline" [D, UG-connect].
- Titles (Control-T) and lower thirds (Control-Shift-T) are connected to the primary storyline [D, UG-keys, UG-titles].
- Visual: a short connection line (stem) joins the connected clip to its parent at the connection point [I; the guide refers to a "dashed yellow line" highlighting connections when selected; see 2.6].
- Connecting into an empty timeline first creates a gap in the primary storyline [D, UG-connect].

### 2.2 Connection point

- Default: the connected clip's **first frame** is connected [D, UG-connect].
- To change it: "Press and hold the Command and Option keys, then click the connected clip at the point where you want to position the connection point" [D, UG-connect].
- Meaning [I]: the chosen frame inside the connected clip becomes the anchor. If the parent region under the old anchor is deleted or trimmed, the child follows whichever parent item holds the new anchor. This lets an editor attach, for example, a sound effect's hit frame to a picture frame.

### 2.3 Lanes

- A connected item has a non-zero lane. Positive lanes are above the parent storyline, negative lanes are below [D, X-dtd: "0 = contained inside its parent (default), >0 = anchored above its parent, <0 = anchored below its parent"]. "When present, anchored items must have a non-zero 'lane' value" [D, X-dtd].
- Video compositing order = lane order. "Items with higher lane indexes composite over elements with lower lane indexes. For audio elements, lane order doesn't affect compositing" [D, X-story]. The primary storyline (lane 0) is the bottom video layer.
- Collision avoidance: two connected clips never overlap in the same lane. When a new or moved connected clip would collide, it is placed in the next free lane further away from the storyline [I; standard observed behavior]. Lanes are compacted visually. There are no empty "tracks" [I].
- Option-Up/Down moves a connected clip between lanes [D, UG-keys].
- **Audio lanes / roles view.** The timeline can show audio grouped by role into "audio lanes": "separate, visually distinct layers in the timeline" (Show/Hide Audio Lanes, Option-Shift-Command-S) [D, UG-interface, UG-keys]. This is a *display* grouping by role. It does not change anchoring [I].

### 2.4 Behavior when the parent changes

| Parent operation | Connected-clip result | Evidence |
|---|---|---|
| Parent moved, rippled, or rearranged | Child moves by the same delta | [D, UG-connect, UG-magnetic] |
| Parent deleted (whole) | Child deleted too | [D, UG-delete, UG-connect] |
| Parent deleted with **`** held | Child keeps its project time. Re-parented. | [D, UG-delete] |
| Parent replaced with gap | Child attached to the new gap clip, same time | [D, UG-delete] |
| Partial range of parent deleted | Child not deleted. "shifted to the closest primary storyline clip" | [D, UG-delete] |
| Upstream clip trimmed (ripple) | Parent ripples, so the child moves with it | [D, UG-magnetic] |
| Parent's **start** trimmed (ripple) by Δ | The parent's remaining frames shift left by Δ in project time. The child is pinned to a parent media frame, so it also shifts left by Δ | [I, from the pinned-frame model §1.0] |
| Parent trimmed so the child's anchor frame falls outside the visible range | **[I — UNVERIFIED]** Recommended: keep the anchor on the same parent. Anchored items may lie outside the parent's range ("[parents] don't limit the time range for anchored items" [D, X-timing]), so the child moves with the parent's media. If the parent is fully removed, the full-delete rule applies. | |
| Any primary edit with **`** held | "preserve the timing and position of connected clips". Applies to moving, trimming, deleting, and audition switching. | [D, UG-connect] |
| Parent bladed | Child stays connected to the half that contains its anchor [I]. **Blade All** (Shift-Command-B) cuts primary *and* connected clips at the position [D, UG-blade]. | |
| Parent retimed (speed) | Child stays attached to the same source frame, so its project time scales [I — UNVERIFIED] | |

### 2.5 Override and disconnect

- **Grave Accent (`)**, held: "Temporarily override clip connections for the selection" [D, UG-keys]. Hold it while dragging or trimming a primary clip to leave connected clips in place in project time.
- **Disconnect Connected Clips** (Clip menu, **Option-`**). Disconnected clips "remain in place, and they're no longer highlighted with a dashed yellow line." They are no longer moved or deleted with primary storyline clips [D, UG-connect, UG-keys]. **Reconnect to Primary Storyline** reverses this. Several clips can be reconnected at once [D, UG-connect]. This is a recent feature (current guide). [I] Model a disconnected clip as a free-floating item at an absolute project time. On reconnect, anchor it to the primary item under its first frame.
- Select all clips connected to an item: **Control-Command-A** [D, UG-keys].

### 2.6 Connected clips have no magnetism of their own

- An individual connected clip is not part of a storyline. Moving or trimming it does not ripple other connected clips [I]. Trimming its edge changes only its own duration.
- To get magnetic behavior among connected clips, put them in a connected (secondary) storyline (§3).

---

## 3. Secondary (connected) storylines and compound clips

### 3.1 Connected storylines

- "Storylines are sequences of clips connected to the primary storyline" [D, UG-storylines].
- Create: select ≥2 connected clips, then Clip > Create Storyline (**Command-G**). Or hold **G** while dragging a clip so that it abuts a connected clip [D, UG-storylines].
- Non-contiguous source clips: gap clips are inserted between them [D, UG-storylines].
- Look: "A gray border appears around the clips, indicating a storyline". When selected, the whole storyline is outlined in yellow. Click the gray border at the top to select the storyline as a unit [D, UG-storylines]. (Use our own visual design. The behavior to keep is: a storyline has a selectable container frame distinct from its clips.)
- Behavior: inside the storyline, the clips are magnetic, exactly like the primary storyline. They support append, insert, replace, overwrite, ripple, roll, slip, and slide [D, UG-storylines]. The storyline as a whole is a single connected item with one connection point to the primary storyline [D/I]. Drag it left or right to connect it elsewhere [D, UG-storylines].
- Adding a transition to a connected clip automatically wraps that clip in a storyline: "When you apply a transition to a clip connected to the primary storyline, a storyline is automatically created for that clip" [D, UG-storylines].
- Break apart: select the storyline and press **Shift-Command-G** (Break Apart Clip Items). Or drag the storyline into the primary storyline [D, UG-storylines].
- Append (E) and overwrite (D) target the selected storyline when one is selected [D, UG-append, UG-overwrite].
- FCPXML: a connected storyline is a `spine` element with a non-zero `lane`, anchored inside a parent story element. `spine` is in the anchorable list [D, X-dtd `anchor_item`].

### 3.2 Compound clips

- A compound clip groups clips (with their connected clips and storylines) into one clip [D, UG-compound].
- Create with **Option-G** (New Compound Clip). With no selection, it creates an empty compound clip [D, UG-keys]. Timeline clips keep their exact layout inside the compound clip. Clips taken from the browser are laid out horizontally in selection order [D, UG-compound].
- Double-click a compound clip to open it in the timeline (nested navigation with back and forward) [D, UG-compound].
- **Shared-reference semantics:** editing a compound clip edits "all instances of that compound clip, including the parent compound clip in the browser" [D, UG-compound]. Clip > **Reference New Parent Clip** gives a timeline instance its own independent copy [D, UG-compound].
- Break Apart (**Shift-Command-G**) replaces the compound clip with its contents. The parent stays in the browser [D, UG-compound].
- Use case: a transition or fade over a clip *together with* its connected clips requires a compound clip first [D, UG-trans-add].
- FCPXML: the definition goes in `resources` as `<media id=…><sequence>…<spine>…</spine></sequence></media>`. Each use is a `<ref-clip ref=…>` [D, X-dtd].

### 3.3 Auditions (brief)

- An audition is a container holding one active "pick" and alternates. Create Audition: **Command-Y**. Open Audition: **Y**. Next and previous pick: **Control-Right / Control-Left**. Finalize: **Option-Shift-Y** [D, UG-keys]. Replace and Add to Audition (**Shift-Y**) [D, UG-keys, UG-replace]. FCPXML element: `audition` [D, X-dtd].
- Switching picks can change duration and ripple. Hold ` to preserve connected clips during audition switching [D, UG-connect].

### 3.4 Multicam clips (behaviour implemented in Vela)

[D*] = FCP behaviour as documented in Apple's user guide, written from the existing knowledge of it; the
exact pages were **not re-checked** when this section was added (2026-12-07). [I] = our product decision.

- A multicam clip groups several angles (cameras, audio recorders) synchronised in one time base; create it
  from browser clips with File/Clip > New Multicam Clip, syncing by timecode, content creation date, start of
  clip, or audio ("Use audio for synchronization") [D*]. Vela offers
  start of clip, start timecode and audio. [I]: one asset per angle (no angle storylines, no Angle Editor yet).
- On the timeline it shows its *active* angle. The Angle Viewer shows all angles while you play or skim;
  clicking an angle **cuts and switches** at the playhead (the clip is bladed and the new part uses the new
  angle) and Option-click **switches** without a cut; keys 1–9 cut/switch, Option-1–9 switch [D*]. Switching can affect video and audio together, video only or audio only
  (FCP highlights these in yellow, blue and green) [D*].
- Each timeline multicam clip keeps its own active angles; cuts between parts of one multicam clip are
  through edits (FCP shows them as dotted lines; joining them back is possible when the angles match) [D*/I].
- FCPXML: `resources/media/multicam/mc-angle(angleID)` holding a storyline per angle in multicam time
  (`tcStart`), used by `<mc-clip ref offset start duration>` with `<mc-source angleID srcEnable="all|video|audio">`
  children for the active angles [D, X-dtd; see §11.5]. Vela writes one gap (up to the sync offset) plus one
  `asset-clip` per angle; compatibility with FCP's importer is **unverified**.

---

## 4. Edit operations

### 4.1 Source to timeline edits

| Edit | Key | Where it lands | Ripple? | Notes / source |
|---|---|---|---|---|
| Append | **E** | End of the primary storyline. If a storyline is selected, the end of that storyline. Playhead and skimmer are ignored. | Extends the project | [D, UG-append] |
| Insert | **W** | Skimmer (if present), else playhead, else range start. Mid-clip, the target is split. | Yes | [D, UG-insert] |
| Connect | **Q** | First source frame at the skimmer or playhead. Video above, audio below. | No | [D, UG-connect] |
| Connect backtimed | **Shift-Q** | Source end at the skimmer or playhead | No | [D, UG-keys] |
| Overwrite | **D** | From the range start, playhead, or skimmer, in the primary or selected storyline. "No clip items are rippled forward, so the duration of your project remains the same." Ignores whole-clip selections in the timeline. | No | [D, UG-overwrite] |
| Overwrite backtimed | **Shift-D** | Source end aligned to the target position | No | [D, UG-overwrite] |
| Replace | **Shift-R** | Replaces the *selected* timeline clip with the source, using the **source duration**. Later clips ripple if the durations differ. | Yes if different | [D, UG-replace] |
| Replace from Start | **Option-R** | Uses the source start but keeps the **target duration**. If the source range is short and media exists, the range extends automatically. | No | [D, UG-replace] |
| Replace from End | drag menu | Uses the source end, keeps the target duration | No | [D, UG-replace] |
| Replace with Retime to Fit | drag menu | Source retimed to the target duration | No | [D, UG-replace] |
| Replace and Add to Audition / Add to Audition | Shift-Y / drag menu | Creates an audition | depends | [D, UG-replace] |
| Insert Gap | **Option-W** | Skimmer or playhead | Yes | [D, UG-insert] |
| Insert default generator (placeholder) | **Option-Command-W** | Skimmer or playhead | Yes | [D, UG-insert, UG-keys] |
| Freeze frame | **Option-F** | Inserts at the timeline playhead (or connects when invoked from the browser) | Yes | [D, UG-keys] |

Replace requires a whole-clip timeline selection, not a range [D, UG-replace]. Overwrite with multiple source clips lays them out in selection order [D, UG-overwrite].

**Three-point editing** [D, UG-3pt]: any three of {source In, source Out, timeline In, timeline Out} define the fourth. Timeline In/Out come from a range selection. Without one, they come from the playhead or skimmer, which acts as In (or as Out when backtimed).

**Drag-and-drop edits** [D, UG-insert, UG-connect, UG-replace]:
- Drop on an edit point in a storyline: insert.
- Drop above or below the storyline: connect.
- Drop onto a clip: a replace menu appears.
- Position tool drop: overwrite.

### 4.2 Blade

- **Blade tool (B)**: click to cut a clip at that frame [D, UG-blade].
- **Blade (Command-B)**: "Cut the primary storyline clip (or the selection) at the skimmer or playhead location" [D, UG-keys]. Works during playback [D, UG-blade].
- **Blade All (Shift-Command-B)**: cuts all clips (primary and connected) at the position [D, UG-keys, UG-blade].
- The result is a **through edit**, shown with a dotted line, because the media is continuous across the cut [D, UG-blade]. Join it with Trim > Join Clips or Delete on the selected through edit [D, UG-blade, UG-keys].
- Each half keeps the effects and settings of the original [I]. Each connected clip stays with the half that contains its anchor [I].

### 4.3 Trimming

General: an edit point has a **left edge** (the outgoing clip's end) and a **right edge** (the incoming clip's start).
- Select them with **[** (left edge), **]** (right edge), or **\\** (both edges). In expanded A/V view: **Shift-[ / Shift-] / Shift-\\** select audio edges, and **Control-[ / Control-] / Control-\\** select video edges [D, UG-keys].
- **Up / Down Arrow** or **; / '** move the playhead to the previous or next edit [D, UG-keys].

| Edit | How | Effect | Source |
|---|---|---|---|
| **Ripple** | Select tool: drag a clip's start or end. Or select one edge and nudge (, . Shift-, Shift-.) or type =/- with a duration. | That clip's duration changes. "Any clips to the right of the edit point are rippled accordingly." Project duration changes. | [D, UG-extend] |
| **Roll** | Trim tool (T): click the *center* of an edit so both sides are selected, then drag, nudge, or type +/- with a timecode | "The overall duration of the project stays the same, but both clips change duration. One gets longer, and the other gets shorter." | [D, UG-roll] |
| **Slip** | Trim tool: drag the middle of a clip | Changes which media is shown. Start and end move together in the source. Position and duration unchanged. Needs handles on both sides. | [D, UG-slip] |
| **Slide** | Trim tool: **Option-drag** a clip | The clip moves (content and duration unchanged). The adjacent clips are trimmed to compensate. "The combined duration of these three clips stays the same." Neighbors need handles. | [D, UG-slide] |
| **Trim Start / Trim End** | **Option-[** / **Option-]** | Trims the start or end of the selected (or topmost) clip to the skimmer or playhead. Ripples. | [D, UG-extend, UG-keys] |
| **Trim to Selection** | **Option-\\** | Trims a clip to the range selection. Ripples. | [D, UG-keys, UG-extend] |
| **Extend Edit** | **Shift-X** | "Extend the selected edit point to the skimmer or playhead position." With both edges selected, this is a roll [D, UG-roll]. With a single edge, it behaves as a ripple [I]. | [D, UG-keys] |
| **Change Duration** | **Control-D**, then type | Sets the clip duration numerically (ripple) [D/I] | [D, UG-keys] |
| **Precision editor** | **Control-E** on a selected edit point | Expanded view of the edit showing unused media | [D, UG-keys] |

Feedback rules:
- While trimming, a timecode overlay shows the delta [D, UG-extend].
- When an edge reaches the end of the available media, the edge turns red (media limit) [D, UG-extend, UG-roll, UG-slip, UG-slide].
- **Show 2-Up When Trimming** (Option-U): the viewer shows the frames on both sides of the edit [D, UG-keys].
- Trims to connected clips change only that clip [I]. Trims in a secondary storyline ripple inside that storyline only [D/I, UG-storylines].
- Trimming a gap clip with the Select tool is a ripple trim of the gap [I].

### 4.4 Range selection, In/Out

- **R**: Range Selection tool. Hold R for temporary use [D, UG-range]. A range can span multiple clips in the timeline [D, UG-range].
- **I / O**: set the range start and end at the skimmer or playhead. **Option-I / Option-O** clears them. **X** sets the range to the clip under the skimmer. **Option-X** clears selected ranges [D, UG-range, UG-keys]. **Shift-Command-I / Shift-Command-O** set *additional* ranges (multiple ranges in a browser clip) [D, UG-keys].
- **Shift-I / Shift-O** move the playhead to the range start or end [D, UG-keys].
- **C** selects the clip under the pointer [D, UG-keys].
- **Command-Up / Command-Down** select the clip above or below at the playhead [D, UG-keys].
- In the browser, a range shows a yellow border, and a range can persist on a clip [D, UG-range].
- Deleting a timeline range removes only that portion and ripples the rest [D, UG-delete]. Edits with a timeline range use it as In/Out (three-point editing) [D, UG-3pt].

### 4.5 Nudge, snapping, skimming

- Nudge: see §1.4. The unit is a frame by default. Audio subframes use Option [D, UG-keys].
- **Snapping (N)**: snaps to "clip boundaries (start and end points), the playhead and the skimmer, markers, keyframes, range selections". Hold N to toggle snapping temporarily while dragging [D, UG-snap]. Snap threshold in pixels: [I — UNVERIFIED]. Recommended: about 8–10 screen pixels.
- **Skimming (S)**: the skimmer is a vertical line (red, per the guide) that follows the pointer and previews the frame under it [D, UG-skim]. **Shift-S** toggles audio skimming [D]. **Option-Command-S** toggles clip skimming, which previews a single clip (for example a connected clip) in isolation [D, UG-skim].
- **Skimmer precedence:** when the skimmer is in the timeline, keyboard edits happen at the skimmer and not at the playhead [D, UG-insert]. Edits fall back to the playhead when the pointer is outside the timeline or skimming is off [I].

### 4.6 Playback (JKL)

| Key | Behavior | Source |
|---|---|---|
| **Space** | Play/pause | [D, UG-play, UG-keys] |
| **J** / **L** | Reverse / forward at 1×. Repeated presses double the speed (2×, 4×, 8×, up to 32×). Pressing the opposite key reverses direction. | [D, UG-play] |
| **K** | Stop | [D] |
| **K + J / K + L** (held) | Tap: step one frame. Hold: play at ½× speed. | [D, UG-play] |
| **Option-J / Option-L** | ½× reverse / forward | [D, UG-keys] |
| **Shift-Space** | Play in reverse | [D, UG-keys] |
| **Option-Space** | Play from playhead | [D, UG-keys] |
| **/** | Play selection | [D, UG-keys] |
| **Shift-?** | Play around (pre-roll and post-roll around the playhead) | [D, UG-keys] |
| **Command-L** | Loop playback | [D, UG-keys] |
| **Left / Right Arrow** | Previous / next frame. Shift: 10 frames. | [D, UG-keys] |
| **Home / End** | Go to beginning / end | [D, UG-keys] |
| **Control-P** | Move the playhead by typing a timecode | [D, UG-keys] |
| **Shift-Command-F** | Play full screen | [D, UG-keys] |

---

## 5. Audio and video components

### 5.1 Expanded vs detached audio

- **Expand Audio (Control-S)** shows video and audio as separate visual parts of the same clip. "The audio and video portions of the clip remain attached to each other." You can also double-click the waveform [D, UG-audio, UG-split]. Clip > Collapse Audio returns it to normal while keeping split edits [D, UG-split].
- **Expand/Collapse Audio Components (Control-Option-S)** shows the per-component and per-channel audio inside the clip [D, UG-audio, UG-keys].
- **Detach Audio (Control-Shift-S)**: "A new audio clip appears as a connected clip beneath the video clip." From then on they are independent clips; the audio is anchored to the video clip [D, UG-audio, UG-keys].

### 5.2 Split edits (J-cuts and L-cuts)

- A J-cut or L-cut is a clip whose audio starts before or ends after its video (named after the shape) [D, UG-split].
- How to create one [D, UG-split]:
  - Expand audio, then drag the video edge or the audio edge independently.
  - Or select an audio or video edit point (Shift-\\ or Control-\\, or \\ for both), then roll with , . or timecode entry.
- **Trim > Align Audio to Video** realigns the audio to the video and removes split edits [D, UG-split, UG-extend].
- Model [I]: in a storyline clip, the video range defines the magnetic footprint (the position in the storyline). The audio range may extend into neighbors' time and overlap their audio. This is how FCPXML represents it: `audioStart`/`audioDuration` on the clip, "Use 'audioStart' and 'audioDuration' to define J/L cuts (i.e., split edits) on composite A/V clips" [D, X-dtd].

### 5.3 Roles and audio lanes

- Default roles: **Video, Titles, Dialogue, Music, Effects**. The **Adjustment Clips, Captions, Subtitles** roles appear when those clip types are created [D, UG-roles]. Subroles and custom roles are supported [D].
- Roles are assigned automatically on import from metadata [D, UG-roles]. Shortcuts: Control-Option-D/E/M/T/V apply the Dialogue, Effects, Music, Titles, and Video roles [D, UG-keys].
- Roles have colors that tint clips [D, UG-roles]. The timeline index (**Shift-Command-2**) lists roles and lets you show, hide, or focus them [D, UG-index, UG-keys].
- "Audio lanes" (Option-Shift-Command-S) group connected and primary audio by role [D, UG-interface].
- Export roles as stems: a multitrack file or separate files [D, UG-roles, UG-share].
- FCPXML: `audioRole` and `videoRole` on `asset-clip`, `role` on `audio`/`video`/`title`, and `audio-role-source` / `audio-channel-source` for components [D, X-dtd].

### 5.4 Audio basics

- Raise or lower volume 1 dB: **Control-= / Control--**. Absolute or relative volume: Control-Option-L / Control-L [D, UG-keys].
- Audio keyframes: Option-click the volume line [D, UG-keyframes].
- Crossfade on an audio edit: **Option-T** [D, UG-keys]. A video transition on an A/V clip automatically adds an audio crossfade [D, UG-trans-intro].
- Solo **Option-S**. Disable or enable a clip **V** [D, UG-keys].

---

## 6. Markers, keywords, ratings, library structure

### 6.1 Markers

- **M** adds a marker at the skimmer or playhead. It works during playback ("on the fly"). **Option-M** adds a marker and opens its editor [D, UG-markers, UG-keys].
- **Control-M** deletes the marker. **Control-Shift-M** deletes all markers in the selection. Drag a marker off the clip to delete it [D].
- **Control-; / Control-'** go to the previous or next marker [D, UG-keys].
- Types: standard marker, to-do marker (incomplete or completed), and chapter marker (with a poster frame offset) [D, X-dtd `marker@completed`, `chapter-marker@posterOffset`; X-describe]. Colors are fixed per type [I].
- Markers belong to **clips** (in clip-local time) and move with them. They are visible in the browser and in the timeline [D, UG-markers]. In FCPXML, `marker start` is in the clip's local/source time [D, X-describe example: a clip with `start="15s"` carries a chapter-marker at `start="18s"`, which is 3 s into the clip].
- Markers are snap targets [D, UG-snap].

### 6.2 Keywords

- **Command-K** opens the keyword editor. Keywords apply to the selected clips or *ranges* [D, UG-keywords].
- **Control-1…9** apply keyword shortcuts. **Control-0** removes all keywords [D, UG-keywords, UG-keys].
- Visual: a blue line over the keyworded range (purple for analysis keywords) [D, UG-keywords].
- **Keyword Collections** appear automatically in the sidebar. They are virtual views containing "pointers (aliases)" to the tagged clips or ranges [D, UG-keywords]. Smart Collections are saved filters [D, X-ref].

### 6.3 Ratings and filters

- **F** marks Favorite (green line). **Delete** marks Rejected in the browser (red line). **U** removes the rating [D, UG-ratings]. Ratings apply to ranges [D, X-dtd `rating start/duration`].
- Browser filters: **Control-C** All Clips, **Control-H** Hide Rejected, **Control-F** Favorites, **Control-Delete** Rejected [D, UG-keys].
- An orange line on browser clips marks ranges used in the open project (View > Browser > Used Media Ranges) [D, UG-ratings].

### 6.4 Libraries, events, projects

- Hierarchy: **Library** contains **Events**; Events contain **Clips** and **Projects** [D, UG-libraries, X-dtd].
- A library is a single bundle on disk with a database. Media can be copied inside it or referenced in external locations [D, UG-libraries].
- Multiple libraries can be open at once. Events and projects can be copied between them [D].
- Projects are stored in events [D, UG-project].
- Project settings: name, event, starting timecode, and video, audio, and render properties. "Automatic" settings adopt the first clip's properties if they match a preset [D, UG-project].
- Keyboard: New Project **Command-N**, New Event **Option-N**, Import **Command-I**, Open Library **Command-O**, Project Properties **Command-J** [D, UG-keys].
- Clips in events are *browser clips* (master clips) that refer to media. A timeline clip is an instance that refers to the same media with its own in/out and effects [I].
- FCPXML: an event cannot be empty on import [D, X-describe].

---

## 7. Effects, keyframes, inspector, color, transitions, titles

### 7.1 Video inspector parameters (intrinsic, built-in on every video clip)

| Group | Parameters | Shortcut / on-screen | Source |
|---|---|---|---|
| **Compositing** | Blend Mode, Opacity | — | [D, UG-blend] |
| **Transform** | Position X/Y, Rotation, Scale (All/X/Y), Anchor X/Y | **Shift-T** on-screen controls: corner handles keep aspect ratio, side handles scale one axis, center drag moves, rotation handle rotates | [D, UG-transform, UG-keys] |
| **Crop** | Type: Trim / Crop / Ken Burns. Left / Right / Top / Bottom. | **Shift-C**. Crop mode scales the result to fill the frame. Ken Burns animates between a start and an end rectangle over the clip duration. | [D, UG-crop, UG-keys; X-dtd `adjust-crop mode (trim|crop|pan)` with two `pan-rect`] |
| **Distort** | Four corner positions (bottom-left, top-left, top-right, bottom-right) | **Option-D** | [D, UG-keys; X-dtd `adjust-corners`] |
| **Spatial Conform** | Fit / Fill / None (default Fit when absent) | — | [D, X-dtd `adjust-conform`] |
| Stabilization, Rolling Shutter, (360°, Cinematic) | — | — | [D, X-dtd] |

Units [I — verify]: Position in pixels relative to frame center. Rotation in degrees. Scale in percent. Opacity 0–100 %. FCPXML stores `position="0 0"`, `scale="1 1"`, `rotation="0"`, and blend `amount="1.0"` [D, X-dtd defaults]. The coordinate convention of FCPXML `position` (percentage of frame height vs pixels) is **[I — UNVERIFIED]**; it must be validated against a real FCP export before interop.

**Blend modes** [D, UG-blend]: "Blend modes only affect the combination of a clip with the clips below it. Any clips appearing above have no effect on this interaction." Lighten keeps the lighter pixel. Multiply makes white transparent.
The menu groups are Normal; Darken family; Lighten family; Contrast family; Difference family; Stencil/Silhouette (alpha and luma); Behind; Alpha Add; Premultiplied Mix [I — from general knowledge, verify the exact list]. Implement standard compositing math. Do not copy Apple's naming order verbatim if it is not needed.

### 7.2 Keyframes

- At least two keyframes are needed for animation. Values are interpolated between them [D, UG-keyframes].
- Add keyframes with the inspector's keyframe button, in the viewer with on-screen controls, or by Option-clicking a curve in the **Video Animation editor** (**Control-V**) or the **Audio Animation editor** (**Control-A**) [D, UG-keyframes, UG-keys]. Option-click the volume line for audio [D].
- Navigate: **Option-; / Option-'** go to the previous or next keyframe [D, UG-keys]. Copy, cut, or paste keyframes: Option-Shift-C / X / V [D, UG-keys].
- Interpolation: linear, smooth, and ease variants [D, UG-keyframes]. FCPXML `keyframe@interp (linear|ease|easeIn|easeOut)` and `@curve (linear|smooth)` [D, X-dtd].
- Keyframe times are in clip-local time, so they move with the clip [I; consistent with FCPXML params inside clips]. Keyframes are snap targets [D, UG-snap].
- Fades: FCPXML `fadeIn`/`fadeOut` on `param` (types linear/easeIn/easeOut/easeInOut) [D, X-dtd].

### 7.3 Effects (general)

- Effects browser **Command-5**. Transitions browser **Control-Command-5** [D, UG-keys].
- Default video effect **Option-E**. Default audio effect **Option-Command-E** [D].
- Copy, paste, or remove effects: Option-Command-C / V / X. Paste or remove attributes (selective): Shift-Command-V / X [D, UG-keys].
- Effects stack in order. In FCPXML, "Video filters are concatenated in the order in which they appear" [D, X-dtd].
- **Adjustment clip** (**Option-A**): a connected clip whose effects apply to everything below it [D, UG-keys; behavior I].

### 7.4 Color

- Color inspector **Command-6**. It "make[s] the Color inspector active and add[s] the Color Adjustments effect" in the current version [D, UG-keys].
- Correction effects: **Color Board** (panes Color / Saturation / Exposure, each with Global, Shadows, Midtones, Highlights pucks; drag up adds, drag down subtracts), **Color Wheels**, **Color Curves**, **Hue/Saturation Curves**, and Color Adjustments [D, UG-colorboard, UG-colorwheels, UG-colorcurves].
- Several corrections can be stacked on one clip [D, UG-colorboard].
- Balance Color **Option-Command-B**. Match Color **Option-Command-M** [D, UG-keys].
- Scopes **Command-7** [D, UG-keys].
- Corrections can be masked with shape or color masks (FCPXML `filter-video-mask`, `mask-shape`, `mask-isolation`) [D, X-dtd].

### 7.5 Transitions

- **Command-T** adds the default transition (Cross Dissolve) to the selected edit points or clips [D, UG-trans-add, UG-keys].
- A video transition on an A/V clip adds an audio crossfade automatically [D, UG-trans-intro].
- **Handles requirement:** "A one-second transition requires one second of video from the end of the left clip and one second of video from the start of the right clip. The transition is placed so that it spans the clips; half of the transition overlaps each clip" [D, UG-trans-how]. The two quoted sentences pull in different directions. "One second from each side" suggests a full `duration` of handle per side. "Half overlaps each clip" suggests a centered transition, which geometrically needs only `duration/2` of unused media beyond the cut on each side. **[I — verify]** Implement the centered geometry (needs ≥ `duration/2` handle per side), and make the handle check a single function so it is easy to change.
- **Insufficient handles:** "you're given the option to overlap media in your project to create the transition". FCP then uses the available handles and overlaps the clips. "This is effectively a ripple edit, and the total duration of your project decreases" [D, UG-trans-how].
- Transitions on a connected clip auto-create a connected storyline [D, UG-storylines]. To fade a clip together with its connected clips, make a compound clip first [D, UG-trans-add].
- Option-drag a transition to copy it to another edit point [D, UG-trans-add].
- Default duration: set in the Editing settings. The default value of 1.0 s is **[I — commonly reported; not confirmed in the pages read]**.
- FCPXML: a `transition` sits in the spine between two clips. "The transition element overlaps the last 2 seconds of the previous video … and the first 2 seconds of the next video" (DTD example) [D, X-dtd].

### 7.6 Titles and generators

- Titles are synthesized clips (no media file). By default they are **connected** above the clip at the playhead, and the underlying clip shows through as the background [D, UG-titles].
- **Control-T** adds the basic title. **Control-Shift-T** adds the lower third [D, UG-keys]. Text is edited in the viewer or the inspector. 2D and 3D titles exist [D, UG-titles].
- Generators (backgrounds, placeholder) are inserted into a storyline. The default generator is Option-Command-W [D, UG-keys].
- FCPXML: `title` referencing an `effect` (Motion template uid), with `text`/`text-style` children [D, X-dtd]. A title's template is proprietary. For interchange, our own titles need a mapping table [I].

---

## 8. Default keyboard shortcuts (most important; Mac keys)

Source: UG-keys (current table), unless noted. On Windows and Linux, map Command→Ctrl and Option→Alt, and keep Control as a distinct modifier or remap it. That cross-platform mapping is our decision [I]. Several FCP shortcuts use Control *and* Command at the same time.

### Tools
| Key | Command |
|---|---|
| A | Select tool |
| T | Trim tool |
| P | Position tool |
| R | Range Selection tool |
| B | Blade tool |
| Z | Zoom tool |
| H | Hand tool |
| Shift-T / Shift-C / Option-D | Transform / Crop / Distort on-screen controls |

### Editing
| Key | Command |
|---|---|
| E | Append to Storyline |
| W | Insert |
| Q / Shift-Q | Connect to Primary Storyline / Backtimed |
| D / Shift-D | Overwrite / Backtimed |
| Shift-R / Option-R | Replace / Replace from Start |
| Option-W | Insert Gap |
| Option-Command-W | Insert default generator |
| Option-F | Insert/Connect Freeze Frame |
| Shift-1 / Shift-2 / Shift-3 | Source: A+V / Video only / Audio only |
| Command-B | Blade (at skimmer or playhead) |
| Shift-Command-B | Blade All |
| Delete | Delete (ripple). Joins a selected through edit. Rejects in the browser. |
| Shift-Delete | Replace with Gap |
| Option-Command-Delete | Delete Selection Only (connected clips attach to the resulting gap) |
| ` (hold) | Override connections |
| Option-` | Disconnect Connected Clips (or Reconnect, per the Connect Clips page) |
| Command-Option-click | Move the connection point |
| Option-Command-Up | Lift from Storyline |
| Option-Command-Down | Overwrite to Primary Storyline |
| Shift-Command-Down | Collapse to Connected Storyline |
| Command-G | Create Storyline |
| G | Toggle Storyline Mode |
| Option-G | New Compound Clip |
| Shift-Command-G | Break Apart Clip Items |
| Option-Left/Right | Move clip left/right in the primary storyline |
| Option-Up/Down | Move connected clip up/down (lane) |
| , / . | Nudge 1 frame (or trim/roll a selected edge) |
| Shift-, / Shift-. | Nudge 10 frames |
| Option-, / Option-. | Nudge audio edit 1 subframe |
| = / - | Positive / negative timecode entry (move, trim, playhead) |
| [ / ] / \\ | Select left / right / both edit edges |
| Option-[ / Option-] | Trim Start / Trim End |
| Option-\\ | Trim to Selection |
| Shift-X | Extend Edit |
| Control-D | Change Duration |
| Control-E | Precision editor |
| Command-T | Add default transition |
| Option-T | Audio crossfade |
| Control-T / Control-Shift-T | Basic title / Lower third |
| Option-A | Adjustment clip |
| V | Enable/disable clip |
| Option-S | Solo |
| Command-R | Retime editor |
| Shift-H / Shift-N / Option-Command-R | Hold / Normal speed / Reset retime |
| Command-Y / Y | Create / Open Audition |
| Control-S | Expand Audio |
| Control-Option-S | Expand/Collapse Audio Components |
| Control-Shift-S | Detach Audio |
| Command-C / X / V | Copy / Cut / Paste Insert |
| Option-V | Paste as Connected |
| Option-Command-V | Paste Effects |
| Command-Z / Shift-Command-Z | Undo / Redo (Redo per the macOS convention) [I] |

### Marking and selection
| Key | Command |
|---|---|
| I / O | Range start / end |
| Option-I / Option-O / Option-X | Clear start / end / ranges |
| X | Select Clip Range |
| C | Select clip under pointer |
| Command-A / Shift-Command-A | Select all / Deselect all |
| Control-Command-A | Select connected clips |
| M / Option-M | Marker / Marker + edit |
| Control-M | Delete marker |
| F / Delete / U | Favorite / Reject / Unrate |
| Command-K | Keyword editor |
| Control-1…9 / Control-0 | Apply keyword N / Remove all keywords |

### Playback and navigation
| Key | Command |
|---|---|
| Space | Play/Pause |
| J / K / L | Reverse / Stop / Forward (multi-press accelerates) |
| Left / Right | Frame back / forward (Shift = 10 frames) |
| Up / Down, ; / ' | Previous / next edit |
| Control-; / Control-' | Previous / next marker |
| Option-; / Option-' | Previous / next keyframe |
| Home / End | Start / end |
| Shift-I / Shift-O | Go to range start / end |
| / | Play selection |
| Shift-? | Play around |
| Command-L | Loop |
| Control-P | Move playhead by timecode |
| S / Shift-S / Option-Command-S | Skimming / audio skimming / clip skimming |
| N | Snapping |

### View and windows
| Key | Command |
|---|---|
| Command-= (+) / Command-- | Zoom in / out (timeline, viewer, browser) |
| Shift-Z | Zoom to fit |
| Command-1 / 2 / 3 | Go to browser / timeline / viewer |
| Command-4 | Show/hide inspector |
| Command-5 / Control-Command-5 | Effects / transitions browser |
| Command-6 | Color inspector |
| Command-7 | Video scopes |
| Shift-Command-2 | Timeline index |
| Control-Command-1 / 2 / 3 | Show/hide browser / timeline / event viewer |
| Control-V / Control-A | Video / audio animation editor |
| Option-Shift-Command-S | Show/hide audio lanes |
| Control-Option-1…6 | Clip appearance presets |
| Command-E | Share to default destination |
| Control-R / Control-Shift-R | Render selection / render all |
| Command-N / Option-N / Command-I | New project / new event / import |
| Option-Command-K | Command Editor (customize shortcuts) |

---

## 9. UI layout and workflow (described in words; our design must be original)

Based on UG-interface and UG-index [D]. Specific proportions are [I].

- **Single window, multiple panes.** The top half holds three panes side by side; the bottom holds the timeline across the full width.
  - **Sidebar (top-left):** libraries → events → keyword and smart collections. Tabs for photos, audio, and titles/generators.
  - **Browser (top-left/center):** clips of the selected event or collection, in filmstrip or list view (Option-Command-2). It shows ranges, ratings, keyword bars, and used-media bars.
  - **Viewer (top-center/right):** plays the skimmed or played source or project. On-screen controls for transform, crop, and distort appear here. An optional *event viewer* shows browser clips side by side with the project. Scopes can be shown.
  - **Inspector (top-right, toggleable):** tabs for Video, Color, Audio, Info, and Text/Title/Generator/Transition (context sensitive), plus project and library properties.
- **Toolbar** (above the panes and the timeline): import, keywords, background-tasks indicator, share, workspace toggles. Above the timeline sit the edit buttons (connect, insert, append, overwrite), the tools pop-up, the skimming, audio-skimming, and solo toggles, and the snapping toggle.
- **Timeline (bottom):** project name and navigation (back/forward through compound clips), the timecode/duration display, the primary storyline as a distinct central band, connected items above and below, and clip appearance controls. The effects and transitions browsers open as panels at the right side of the timeline.
- **Timeline index (left of the timeline, toggleable):** lists clips, tags (markers, keywords), roles, and captions. Click an entry to navigate. Use the roles list to show or hide roles and audio lanes.
- **Workflow:** import into an event → review and organize (ratings, keywords) in the browser → create a project → assemble (E/W/Q/D) → refine (trim, connected B-roll, storylines) → audio (roles, levels, split edits) → effects, color, titles → share.
- **Workspaces:** saved pane layouts (for example default, organize, color & effects) [D/I, UG-interface mentions workspace customization].

---

## 10. Media, rendering, export

- **Optimized media:** Apple ProRes 422 transcodes, for performance and color fidelity [D, UG-proxy].
- **Proxy media:** ProRes 422 Proxy or HEVC at 12.5 %–100 % of the original frame size [D, UG-proxy]. Created on import or later (File > Transcode Media). Transcoding runs in the background [D].
- Viewer playback: **Optimized/Original** vs **Proxy Preferred** vs **Proxy Only** [D, UG-proxy]. A missing proxy shows a warning indicator [D].
- The guide advises switching back to optimized/original before sharing to ensure full quality [D, UG-proxy]. Recommended product behavior: export always uses full-resolution sources unless the user explicitly chooses a proxy export [I].
- **Background rendering:** renders segments that cannot play in real time (effects, transitions, generators, titles) into temporary render files [D, UG-bgrender]. It starts after a short idle period; the current guide states 0.3 seconds after you stop working [D, UG-bgrender — value as reported by the current guide; older versions defaulted to a longer delay]. It can be turned off or adjusted in settings [D]. A dotted indicator over the timeline ruler marks unrendered sections [D].
  - Render Selection **Control-R**. Render All **Control-Shift-R** [D, UG-keys].
- **Render files:** stored in the library (or a user-defined external location). They can be deleted (unused, or all, per clip, project, event, or library) and are regenerated as needed from the original media [D, UG-renderfiles]. The project's render codec is a project property (for example a ProRes variant) [D, UG-project "render properties"].
- **Share (export):**
  - Share to default destination **Command-E** [D, UG-keys].
  - Destinations [D, UG-share]: Export File (a master or QuickTime movie in a chosen codec), Apple Devices presets, social or web presets, HEVC (optional HDR), MV-HEVC for spatial video, image sequence or still frame, roles as separate files (stems), Compressor settings, and **bundles** that export several outputs at once.
  - Destinations are customizable [D].
  - Sharing runs as a background task [I].
  - XML: File > Export XML produces FCPXML (see §11). From 1.10 on, the output is a `.fcpxmld` bundle [D, RN: "Updates FCPXML to version 1.10 with new bundle format"].

---

## 11. FCPXML

### 11.1 Versions

| FCPXML | Introduced with | Evidence |
|---|---|---|
| 1.0–1.4 | FCP X 10.0.x–10.1.x | legacy DTDs archived at developer.apple.com ([1.0](https://developer.apple.com/library/archive/documentation/Miscellaneous/Conceptual/LegacyDTDsFinalCutPro/FCPXMLDTDv1.0/FCPXMLDTDv1.0.html)). The exact version mapping is [I] |
| 1.5 | 10.2 ("XML 1.5 … XML 1.4 continues to be supported") | [D, RN] |
| 1.6 | 10.3 ("XML 1.6 supports role-based audio components") | [D, RN] |
| 1.7 / 1.8 | 10.4 / 10.4.1 | [I] |
| 1.9 | 10.4.9 ("FCPXML 1.9 requires Final Cut Pro 10.4.9 or later") | [D, X-ref] |
| 1.10 | 10.6 ("with new bundle format", `.fcpxmld`) | [D, RN]. The full DTD is public on developer.apple.com [D, X-dtd] |
| 1.11 | 10.6.6 | [I — UNVERIFIED, not in the release notes read] |
| 1.12 | 10.8 | [D, RN] |
| 1.13 | 11.0 | [D, RN] |
| 1.14 | 12.0 | [D, RN]. One secondary search snippet said 12.2. Trust the release notes. |
| 1.15 | 13.0 | [D, RN] |

Recommendations [I]:
- The importer accepts 1.8–1.15 and ignores unknown elements and attributes leniently.
- The exporter writes **1.10** first (its DTD is fully public; FCP versions from 10.6 accept it), as a plain `.fcpxml` file or a `.fcpxmld` bundle (`Info.fcpxml` inside). Version-gate the newer features.
- Validate against the DTD. FCP "rejects the import operation completely" if the document does not match the DTD [D, X-dtd].

### 11.2 Document structure [D, X-dtd, X-create]

```
fcpxml(version)                       root; DTD: (import-options?, resources?, (library | event* | event_item*))
 ├─ import-options/option(key,value)  e.g. key="library location"
 ├─ resources                         shared, ID-referenced: format | asset | effect | media | locator
 │    ├─ format(id, name, frameDuration, width, height, colorSpace, …)
 │    ├─ asset(id, name, start, duration, hasVideo, hasAudio, format, audioSources, audioChannels, audioRate, …)
 │    │     └─ media-rep(kind=original-media|proxy-media, src=file URL)   (+ metadata/md)
 │    ├─ effect(id, name, uid)        titles, transitions, filters reference these
 │    └─ media(id, name)              compound clip (sequence) or multicam definition
 └─ library(location)
      └─ event(name)
           ├─ asset-clip | clip | ref-clip | sync-clip | mc-clip | audition   (browser clips)
           ├─ keyword-collection | smart-collection | collection-folder
           └─ project(name)
                └─ sequence(format, duration, tcStart, tcFormat, audioLayout, audioRate, renderFormat)
                     └─ spine                          ← the PRIMARY storyline
                          ├─ asset-clip / clip / ref-clip / gap / title / audition / … (lane 0, serial)
                          │     ├─ (anchored items: lane≠0)  asset-clip | title | spine(=connected storyline) | …
                          │     ├─ markers, keywords, ratings (clip-local time)
                          │     └─ adjust-* , filter-video, filter-audio (effects)
                          └─ transition(offset, duration)  between two spine items
```

Element notes [D, X-dtd]:
- `asset-clip` refers to one `asset`, and "all available media components in the asset are implicitly included". Use `srcEnable (all|audio|video)` to use only video or only audio. It has `audioRole` and `videoRole`.
- `clip` is a generic container with exactly one primary item plus anchored items.
- `sync-clip` is a synchronized clip. `mc-clip` refers to `media/multicam`. `ref-clip` refers to `media/sequence` (a compound clip).
- `gap` is a placeholder. It can hold anchored items and cannot itself be anchored.
- `audio` and `video` are single-component references.
- Effects are `filter-video` and `filter-audio` (concatenated in order), and intrinsic `adjust-transform`, `adjust-crop`, `adjust-corners`, `adjust-blend`, `adjust-conform`, `adjust-volume`, `adjust-panner`, and more.
- Animation: `param` → `keyframeAnimation` → `keyframe(time, value, interp, curve)`.
- Speed changes: `timeMap/timept`. Frame-rate conform: `conform-rate`.

### 11.3 Time representation [D, X-timing, X-dtd]

- Time values are "a rational number of seconds with a 64-bit numerator and a 32-bit denominator", written `N/Ds`. Examples: `1001/30000s` is one frame at 29.97, `1001/60000s` one frame at 59.94. Whole seconds may be reduced, for example `5s`.
- Timing values are typically frame multiples. On import, FCP inserts a gap when timing is not frame-aligned, with a warning [D, X-timing].
- `format@frameDuration` gives the frame duration (for example `100/2400s` = 24 fps, `1001/24000s` = 23.976, `100/2500s` = 25, `1001/30000s` = 29.97).
- Implementation [I]: store times as exact rationals (int64/int32) or as integer frames plus a timebase. Never use floats. Reduce fractions on output. Represent everything on the sequence's frame grid, plus audio subframes (sample-accurate) for audio-only edits.

### 11.4 Timing attributes and coordinate spaces [D, X-timing, X-dtd]

| Attribute | Meaning |
|---|---|
| `offset` | "An element's location in parent time, or base element's time for an anchor." Default `0s`. |
| `start` | "The start of an element's local timeline used to schedule its contained and anchored items." For a media clip, this is the source in point. Default `0s`. |
| `duration` | "An element's extent in parent time." |
| `lane` | 0 = contained (default). >0 = anchored above. <0 = anchored below. |
| `tcStart` (sequence/media) | Timecode origin. Spine children's offsets are expressed from it. For example, with `tcStart="3600s"` the first spine item has `offset="3600s"` [D, CAFE example: `sequence tcStart="7446320/2000s"` with first spine item `gap offset="37231600/10000s"`, which is the same instant, 3723.16 s]. |

- "The parent elements limit the time range for contained items. But, they don't limit the time range for anchored items" [D, X-timing]. So a connected clip may extend past its parent's ends.
- Contained spine items: `offset` is in the spine's (sequence's) time. Consecutive items satisfy `next.offset = prev.offset + prev.duration`, except across transitions (see 11.6) [I, follows from serial ordering].
- **Anchored items (connected clips):** `offset` is in the **parent clip's local time**, which is the parent's *source* time domain starting at the parent's `start`. Project position:
  `projectTime(child) = projectTime(parent) + (child.offset − parent.start)` [D formula components; the arithmetic is our derivation, and it is also confirmed by the CAFE example, where a gap with `start="3600s"` carries an audio clip `lane="-1" offset="3600s"`, which sits at the gap's first frame].
- Markers, keywords, and ratings inside a clip use the clip's local time (`start` in the same domain as the clip's `start`) [D, X-describe example].
- **Connected storyline** = `<spine lane="N" offset="…">` anchored in a parent clip. The `spine` element has no `start` attribute in the DTD. Whether its children's `offset`s begin at 0 or continue in the parent's time domain is **[I — UNVERIFIED]**. Robust import rule: compute each child's position relative to the first child's `offset` (storyline children are contiguous from the storyline's beginning). For export, pick one convention and validate it by round-tripping through FCP.
- **Connection point:** the DTD has no attribute for a connection point other than the first frame. How FCP serializes a moved connection point is **[I — UNVERIFIED]**. Expect it to be lost or normalized on interchange.
- Split edits: `audioStart`/`audioDuration` on `clip`/`asset-clip`/`ref-clip`/`sync-clip`/`mc-clip` [D, X-dtd].

### 11.5 Compound clips, multicam, auditions [D, X-dtd]

- Compound clip: `resources/media(id)/sequence/spine`, used via `<ref-clip ref="mediaId" offset start duration>`.
- Multicam: `resources/media/multicam/mc-angle(angleID)`, used via `<mc-clip ref>` + `mc-source(angleID, srcEnable)`.
- Audition: `<audition>` contains the active pick first, then the alternates.

### 11.6 Transitions [D, X-dtd]

- A `transition` is a child of the `spine` between two items. Its `offset` is where the overlap begins and its `duration` is the overlap length. "The transition element overlaps the last 2 seconds of the previous video … and the first 2 seconds of the next video."
- Implication [I — verify against a real export]: across a transition, the two adjacent clips overlap by the transition duration. The outgoing clip's `duration` includes its handle portion, and the incoming clip's `offset` equals the transition's `offset`, with `start` moved back into its handle by the overlap amount. With a centered transition, each clip extends by `duration/2` past the cut.

### 11.7 Minimal example (written for this spec; values are self-consistent)

Assumptions: 1080p 29.97 fps, so 1 frame = `1001/30000s`. Write `f(n)` = `n×1001/30000 s`.
- Clip A uses source frames 60–225 (165 f) at project 0. A centered 30 f cross dissolve sits on the cut at project frame 150.
- Clip C's visible in-point is source frame 300.
- A B-roll clip is connected on lane 1 at project frame 30. A music bed is connected on lane −1 at project frame 0.
- A gap of 90 f carries a two-clip connected storyline.
- Total = 360 f.

```xml
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE fcpxml>
<fcpxml version="1.10">
  <resources>
    <format id="r1" name="FFVideoFormat1080p2997" frameDuration="1001/30000s"
            width="1920" height="1080" colorSpace="1-1-1 (Rec. 709)"/>
    <!-- 600-frame A/V sources -->
    <asset id="r2" name="A" start="0s" duration="600600/30000s" hasVideo="1" hasAudio="1"
           format="r1" audioSources="1" audioChannels="2" audioRate="48000">
      <media-rep kind="original-media" src="file:///media/A.mov"/>
    </asset>
    <asset id="r3" name="B" start="0s" duration="600600/30000s" hasVideo="1" hasAudio="1"
           format="r1" audioSources="1" audioChannels="2" audioRate="48000">
      <media-rep kind="original-media" src="file:///media/B.mov"/>
    </asset>
    <asset id="r4" name="Music" start="0s" duration="600600/30000s" hasVideo="0" hasAudio="1"
           audioSources="1" audioChannels="2" audioRate="48000">
      <media-rep kind="original-media" src="file:///media/music.wav"/>
    </asset>
    <asset id="r5" name="C" start="0s" duration="600600/30000s" hasVideo="1" hasAudio="1"
           format="r1" audioSources="1" audioChannels="2" audioRate="48000">
      <media-rep kind="original-media" src="file:///media/C.mov"/>
    </asset>
  </resources>

  <library>
    <event name="Example Event">
      <project name="Magnetic Example">
        <sequence format="r1" duration="360360/30000s" tcStart="0s" tcFormat="NDF"
                  audioLayout="stereo" audioRate="48k">
          <spine>
            <!-- A: project 0..165f (incl. 15f transition handle); source in = 60f -->
            <asset-clip name="A" ref="r2" offset="0s" start="60060/30000s"
                        duration="165165/30000s" audioRole="dialogue">
              <!-- connected B-roll, lane 1, at project frame 30:
                   offset = A.start + 30f = 90f  (parent-local time) -->
              <asset-clip name="B" ref="r3" lane="1" offset="90090/30000s"
                          start="0s" duration="60060/30000s" srcEnable="video"/>
              <!-- connected music, lane -1, at project frame 0: offset = A.start.
                   It runs 300f, i.e. past A's end; allowed for anchored items. -->
              <asset-clip name="Music" ref="r4" lane="-1" offset="60060/30000s"
                          start="0s" duration="300300/30000s" audioRole="music"/>
              <!-- marker at project frame 45 -> clip-local 60f+45f = 105f -->
              <marker start="105105/30000s" duration="1001/30000s" value="Beat"/>
            </asset-clip>

            <!-- 30f cross dissolve centered on the cut at 150f: overlap 135f..165f -->
            <transition name="Cross Dissolve" offset="135135/30000s" duration="30030/30000s"/>

            <!-- C: starts at 135f inside the overlap; visible cut-in = source 300f,
                 so start = 300f - 15f = 285f; ends at project 270f -->
            <asset-clip name="C" ref="r5" offset="135135/30000s" start="285285/30000s"
                        duration="135135/30000s" audioRole="dialogue"/>

            <!-- gap 270f..360f carrying a connected storyline at its first frame -->
            <gap name="Gap" offset="270270/30000s" start="3600s" duration="90090/30000s">
              <spine lane="1" offset="3600s">
                <!-- child offsets shown relative to the storyline's own start (see §11.4 caveat) -->
                <asset-clip name="B2" ref="r3" offset="0s" start="120120/30000s" duration="45045/30000s"/>
                <asset-clip name="C2" ref="r5" offset="45045/30000s" start="0s" duration="45045/30000s"/>
              </spine>
            </gap>
          </spine>
        </sequence>
      </project>
    </event>
  </library>
</fcpxml>
```

Caveats [I]:
1. The transition is written without a `filter-video` effect reference. A real FCP export includes an `effect` resource for the dissolve.
2. The gap's `start="3600s"` mirrors FCP-exported files [CAFE]. `0s` is also DTD-valid.
3. The connected-storyline child-offset convention is unverified (§11.4).
4. `audioRate="48k"` uses the DTD's `audioHz` enumeration.

---

## 12. Magnetic-timeline acceptance tests (derived; for QA)

Notation: frames at 30 fps. The primary storyline is `[A(0,100) B(100,50) C(150,80)]`, where (pos, dur) are in project frames. Each clip has handles of ≥60 f on both sides unless stated. Connected `X` is on lane +1, anchored to B at project frame 120 (B-local +20). Tag = the evidence level of the expected result.

| # | Action | Expected result | Tag |
|---|---|---|---|
| T1 | Select tool: delete B | `[A(0,100) C(100,80)]`. X deleted. Duration 180. | D |
| T2 | Shift-Delete B | `[A Gap(100,50) C(150,80)]`. X attached to the Gap at 120. Duration 230. | D |
| T3 | Hold ` + Delete B | `[A(0,100) C(100,80)]`. X stays at project 120 and is re-parented to C (C-local +20). | D (rule) / I (re-parent target) |
| T4 | Select tool: drag C before A | `[C(0,80) A(80,100) B(180,50)]`. X moves with B to 200. | D |
| T5 | Position tool: drag B to start at 160 | `[A(0,100) Gap(100,50) C'(150,10) B(160,50) …]`: C is overwritten from 160 to 210, its remainder C''(210,20) stays. Duration unchanged (230). X moves to 180. | D (overwrite+gap) / I (exact split) |
| T6 | Ripple-trim A's end −10 (Select tool) | `A(0,90) B(90,50) C(140,80)`. X moves to 110. Duration 220. | D |
| T7 | Ripple-trim B's start +10 (Select tool) | B shows source +10, `B(100,40)`, C at 140. X stays pinned to its B media frame and moves to 110 (B-local frame unchanged). | I (pinned-frame model) |
| T8 | Roll the A|B edit +10 (Trim tool) | `A(0,110) B(110,40) C(150,80)`. X stays at 120 (still within B's media frame) and the duration is unchanged. | D (roll) / I (X) |
| T9 | Slip B +10 | Positions unchanged. B's source shifts +10. X moves to project 110: it is pinned to B's media, so slipping B moves the frame it is attached to. | I — UNVERIFIED (FCP may keep X's project time; decide and document) |
| T10 | Slide B +10 | `A(0,110) B(110,50) C(160,70)`. Duration unchanged. X moves to 130. | D (slide) / I (X) |
| T11 | Insert D(30f) at skimmer=125 (mid-B) | `[A B1(100,25) D(125,30) B2(155,25) C(180,80)]`. X (anchored at B-local +20, inside B1) stays at 120. | D (split) / I (X) |
| T12 | Insert D(30f) at skimmer=110 | B split at 110: `B1(100,10) D(110,30) B2(140,40)`. X is in B2 (B-local +20 ≥ 10) and moves to 150. | D / I |
| T13 | Overwrite D(30f) at 140 | `[A B(100,40) D(140,30) C'(170,60)]`. Duration unchanged 230. X stays at 120. | D |
| T14 | Append D | D at 230. Playhead ignored. | D |
| T15 | Connect D at 10 with Q | D on lane +1 (video), anchored to A at local 10. An audio-only source goes to lane −1. | D |
| T16 | Connect D overlapping X in lane 1 | D placed in lane 2 (collision avoidance). | I |
| T17 | Blade B at 125 (Command-B) | `B1(100,25) B2(125,25)` with a through edit. X is attached to B1. Delete on the through edit rejoins B. | D / I (X) |
| T18 | Command-T on the A|B edit, 30 f default, handles OK | 15 f borrowed from each side, centered. Positions and duration unchanged. | D (centered) / I (exact borrow) |
| T19 | Command-T on an edit with zero handles, choose "overlap" | The clips overlap by the transition duration. The project duration decreases by 30 f. | D |
| T20 | Delete a range 110–130 (inside B) | B becomes 30 f long. C at 130. X (at 120, inside the deleted range) is not deleted. It is moved to the nearest primary clip. | D |
| T21 | Lift B (Option-Command-Up) | B becomes a connected clip on a Gap(100,50). X (connected to B) travels with B, attached to B. No ripple. | D (lift) / I (X) |
| T22 | Nudge X by "." ×3 | X moves to 123 and is re-anchored (still on B). | D (nudge) / I |
| T23 | Nudge X to 160 (past B's end) | X is re-anchored to C (C-local +10). | I |
| T24 | Option-W at 100 (between A and B) | `[A Gap(100,g) B(100+g,50) C …]`, where g is the default gap length. Downstream ripple. X moves by g. | D / I (gap length) |
| T25 | Snapping on, drag X near the playhead | X snaps to the playhead, edit points, markers, or keyframes. With N held, no snapping. | D |
| T26 | Any of T4/T6/T10 with ` held | X keeps project time 120. If B no longer covers 120, X is re-parented to the primary item at 120. | D (rule) / I (re-parent) |
| T27 | Create Storyline from X and Y (Y on lane 1 at 170–190) | One connected storyline `[X, Gap(…), Y]` anchored at X's connection. A gap fills the hole. | D |
| T28 | Trim the end of a clip inside a connected storyline | Ripples later clips *in that storyline only*. The primary storyline is unaffected. | D / I |
| T29 | Undo after any of the above | Exact prior state, including anchors and lanes. | I (product requirement) |

---

## 13. Open questions to settle by product decision (FCP behavior unknown or undocumented)

1. The exact re-parenting rule when ` is used and the original parent no longer covers the connected clip's time (T3, T26). Proposal: the primary item under the child's connection point. If that is a transition region, use the incoming clip.
2. Slip and retime effects on connected clips (T9). Pinned-to-media-frame is the documented model in FCPXML (offset in parent source time). FCP's UI behavior on slip is not documented.
3. The default gap duration, the default transition duration (1 s?), the default still and title durations.
4. Select-tool nudge of a whole primary-storyline clip.
5. FCPXML: child offset convention inside a connected `spine`, and the serialization of moved connection points.
6. The FCPXML `adjust-transform position` units.

## 14. Source list

Apple Final Cut Pro User Guide (support.apple.com/guide/final-cut-pro): all `UG-*` URLs in §0.
Apple keyboard shortcuts: https://support.apple.com/guide/final-cut-pro/ver90ba5929/mac
Apple release notes: https://support.apple.com/102825
Apple FCPXML Reference: https://developer.apple.com/documentation/professional-video-applications/fcpxml-reference
Apple FCPXML DTD 1.10: https://developer.apple.com/documentation/professional-video-applications/document-type-definition
Apple Timing Attributes: https://developer.apple.com/documentation/professional-video-applications/timing-attributes
Apple Story Elements: https://developer.apple.com/documentation/professional-video-applications/story-elements
Apple Creating FCPXML Documents: https://developer.apple.com/documentation/professional-video-applications/creating-fcpxml-documents
Apple Describing FCP Items in FCPXML: https://developer.apple.com/documentation/professional-video-applications/describing-final-cut-pro-items-in-fcpxml
Legacy FCPXML DTDs: https://developer.apple.com/library/archive/documentation/Miscellaneous/Conceptual/LegacyDTDsFinalCutPro/FCPXMLDTDv1.0/FCPXMLDTDv1.0.html
fcp.cafe FCPXML notes: https://fcp.cafe/developers/fcpxml/
