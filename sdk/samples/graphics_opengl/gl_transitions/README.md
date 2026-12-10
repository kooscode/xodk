gl_transitions
==============

![screenshot](screenshot.png)

Every effect of `<xodk/graphics/gl/transitions.hpp>`, from one screen to the next: fades, wipes, a melt, a slide, a flip, an iris,
pixelate, smear, ripple, swirl, dust to dust, shatter and reassemble, and explode to pixels and reassemble. Four scenes take turns behind the list.

- **Inside the title:** the old scene is drawn once more into the transition's old screen (`gl::BeginOldScreen`), the
  next one into its new screen each frame (`gl::BeginNewScreen`), and `gl::DrawTransition` draws the effect from the
  two.
- **Across a relaunch:** the title starts itself again with the effect in its launch data. Its last frame stays on
  screen through the reboot; the new run takes it with `video::TakePreviousTitleFrame` before its window and plays the
  effect from it (`gl::SetOldScreenFromPreviousTitle`).
- **From XODK Dash:** the dash's last frame turns to dust that blows away as the sample's dust blows in.

**Controls:** up and down choose an effect, left and right its length (0.3 to 5 s), X plays it here, A relaunches with it, Y held pauses a transition, BACK (or
Escape) ends the title.
