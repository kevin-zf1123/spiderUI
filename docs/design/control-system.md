# Proposal for continuous UI motion

[简体中文](../zh/design/control-system.zh.md) · [spiderUI](../../README.md)

A tool picker enlarges the item nearest the pen. When the pen leaves the row, the item should shrink from its current size. If the pen returns during that motion, the item should continue from its current speed and catch up with the moving pen within half a second.

This proposal describes a reusable proportional–integral–derivative (PID) controller for visual properties. The [switch](../../include/spiderui/switch.hpp) already exposes its own animation state. The proposed controller has no public API yet.

## Separate picking from motion

The host would test the pointer against the original layout, including the current scroll position. It would convert the distance from each item to the pointer into a target size and offset. A growing icon must keep the same hit area so that crossing its painted edge cannot select a neighbor.

Each control on each surface would own its target, displayed value, velocity and accumulated error. A frame would sample the latest target, advance the active channels using one monotonic timestamp and invalidate the controls whose output changed. The host would still handle presses, releases and cancellation in order. Coalescing applies only to target updates.

## Handle a reversal

| Input | Proposed response |
| --- | --- |
| The pointer leaves a row | Set the target to the resting size. Keep the current value and velocity. |
| The pointer returns while the icon shrinks | Accelerate toward the new size. Bound the extra lift and return to the live response within 0.5 s. |
| The pointer stays at a scrolling edge | Update distances as the row moves underneath it. Continue picking in layout coordinates. |
| The clock repeats or a frame stalls | Skip a zero interval and subdivide or cap long intervals. Bound integral accumulation when output reaches a limit. |
| Motion settles | Stop scheduling frames once both the error and speed fall below their thresholds. |
| The host cancels, removes the control or enables reduced motion | Resolve to the host's accepted value and clear stored motion. |

Proportional response pulls toward the target. Integral response can remove persistent error, with a limit to prevent overshoot after a long hold. A filtered derivative of the displayed value provides damping without a spike when the pointer target jumps. A picker can start with zero integral gain.

## Evaluate the design

Replay the same path at 60, 90 and 120 Hz and compare the value and velocity at equal elapsed times. Include sparse events, event bursts, repeated reversals, both ends of a scrolling row, a stalled frame and a cancelled press. Check that the icon stays within bounds and the selected item remains stable.

Measure update time and allocations on desktop and mobile as the number of active properties grows. Keep per-frame state reusable and check that settled controls request no frames.
