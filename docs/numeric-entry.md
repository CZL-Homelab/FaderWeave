# Numeric entry for sliders

[Home](../README.md) · [Verification](verification.md) · [Architecture](architecture.md)

**中文摘要：** 每一个等价于滑块的数值控件都支持直接键入数值，滑块本身保留。显示值可点击编辑；按 Enter（或失焦）提交，按 Esc 取消。提交复用滑块自身的 `input` + `change` 事件，预览与撤销只触发一次；超出范围或无法解析的值被拒绝，不会静默钳位；未完成的半截输入永不进入混音。禁用输入不提供编辑。实现见 [`apps/console/numeric-entry.mjs`](../apps/console/numeric-entry.mjs)，仅使用合成/模拟数据测试，真实设备收听验证后置。

## The rule

Every slider-equivalent numeric control supports direct typing. The slider is
retained: dragging, keyboard adjustment and direct entry all stay available
for the same value. A control is covered only when its range input is marked
and bound (see below); an unmarked range has no numeric entry.

The displayed value is the entry point. Clicking it opens a text editor
prefilled with the current numeric value and selects it. Only a completed,
validated commit may change the underlying value.

## Helper contract

The shared helper is [`apps/console/numeric-entry.mjs`](../apps/console/numeric-entry.mjs).
It has no dependencies and touches no audio path directly.

### Binding

- Mark a range with `data-numeric` and `data-numeric-format`
  (`"db"`, `"plain"` or `"pan"`; an omitted or unknown format falls back to
  `"plain"`).
- Call `bindNumericEntries(root)` after the markup is in the document. It
  returns one handle per newly bound input; rebinding an already-bound input
  is a no-op.
- After code writes `input.value` directly (for example a re-render that
  syncs values), call `refreshNumericEntries(root)` to re-sync the displayed
  entries. Slider drags fire `input` and refresh themselves.
- `handle.destroy()` removes the editor and entry, restores the input, and
  unbinds it.

### Editing and commit

- **Enter** commits; **Esc** cancels (restoring the displayed value and
  leaving the range untouched). Blurring the editor takes the same commit
  path as Enter.
- Commit parses leniently in form only: surrounding whitespace, a decimal
  comma, Unicode minus signs, and a trailing `dB`/`db`/`%` are accepted.
  Anything else that is not a plain decimal number is unparsable.
- A committed value must be finite and inside the range's `min`/`max`.
  Out-of-range or unparsable values are **rejected**: the display is
  restored, focus returns to the slider, and no `input`/`change` event is
  dispatched. Values are never silently clamped to the range edge.
- A valid value is snapped to the range's `min`/`step` grid (with
  binary-float dust rounded away) and, if it differs from the current
  value, written to the input followed by a bubbling `input` event and
  then a bubbling `change` event — in that order, exactly once. Existing
  preview and undo handling therefore applies once, as if the value had
  been set by the slider.
- **Half-typed values never reach the mix.** The editor is a separate text
  field; no event is dispatched while typing, and only the final snapped
  value is published on commit.
- **Disabled inputs get no entry.** The entry is hidden while the range is
  disabled and cannot be opened.

### Formats

| Format | Display | Example ranges |
| --- | --- | --- |
| `db` | `−∞` at or below −60, otherwise `<value> dB` | faders, sends |
| `plain` | bare number, step-aware precision | wet, effect parameters, XY axes |
| `pan` | `C` at 0, `L<n>` below 0, `R<n>` above 0 | pan controls |

## Coverage

A surface is covered when its ranges are marked and bound; verify with a
search for `data-numeric` and a `bindNumericEntries` call for that view.

| Surface | Controls | Format |
| --- | --- | --- |
| Console | fader, send, pan | `db` / `db` / `pan` |
| Console graph | graph send (`#graph-send`) | `db` |
| Submix | submix faders | `db` |
| Ambience | wet sliders | `plain` |
| Workflow inspector | inspector parameters | `plain` or `db`, per parameter |
| Canvas widgets | effect parameters | `plain` (step-aware) |
| Canvas widgets | XY pad axes | `plain` |
| Deck / panel | gain | `db` |

New slider-equivalent controls must be marked and bound at creation, using
the format that matches how the value is displayed elsewhere. Do not add a
separate per-view entry implementation; extend the shared helper instead.

## Test boundaries

- Test with synthetic and simulated data only: headless-browser checks with
  the synthetic catalog, in-memory state, and no real devices.
- Cover, per surface: Enter commit applies preview and undo exactly once,
  Esc cancels, out-of-range and unparsable input is rejected without
  dispatching events, disabled inputs show no entry, direct `input.value`
  writes re-sync via `refreshNumericEntries`, and rebinding is a no-op.
- Real-device listening — confirming the typed level is heard at the
  receiving end — is deferred and is not established by these tests. A
  configured value is not verified sound until checked on hardware.
