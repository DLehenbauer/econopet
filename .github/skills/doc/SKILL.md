---
name: doc
description: 'Review and improve source documentation. Use /doc to refine comments, review documentation added in the git diff, add missing IntelliSense documentation, and clarify contracts and implementation rationale without fixing code.'
user-invocable: true
---

# Review and improve source documentation

Review and improve source comments for a developer familiar with the language
but not this codebase. Refine existing and newly added documentation, fill
meaningful gaps, and prefer clarity over brevity without unnecessary verbosity.
Keep all documentation in source comments. Do not create separate Markdown
files.

## Identify the scope

- Use the target specified with `/doc`, otherwise the IDE selection, otherwise
  the entire active file. If none is available, ask the user.
- Read surrounding code for context, but edit only the target (plus a
  doc-comment immediately outside a selected declaration when required by the
  language or IntelliSense).
- Treat attached editor snapshots as read-only. Locate the matching writable
  file and verify it matches before editing, or provide suggested text if it is
  missing or materially different.

## Understand, review, and improve

- **Verify claims with bounded tracing:** Read applicable repository, file, and
  domain instructions (including ROM, hardware, or timing evidence rules). Trace
  definitions, callers, signal drivers, consumers, invariants, ownership, and
  error handling only far enough to support a specific claim, then stop. Never
  infer correctness from names or existing comments, and distinguish current
  behavior from intent, requirements, and hardware guarantees.
- **Review diffs and existing comments:** Inspect staged and unstaged git diffs
  in scope against the surrounding implementation, not in isolation, and
  consider clearer ways to explain each concept. Correct factual errors,
  misleading omissions, ambiguous scope, unexplained codebase jargon, and
  inconsistent terminology. Preserve valid comments and exact conditions, units,
  exceptions, and limitations (never trade precision for smoother prose).
- **Document interfaces at declarations:** Give every type, member, global
  field, and function in scope concise IntelliSense-compatible documentation
  (classes, structs, enums, fields, methods, enum values, or language
  equivalents such as Python docstrings) where tooling associates it with the
  declaration. Cover purpose, parameters, return values, side effects,
  ownership, constraints, and failure behavior when relevant. Keep
  implementation details out of declaration doc-comments and move misplaced ones
  beside the relevant code.
- **Document implementation beside the code:** Group multi-step function or
  method bodies into conceptual phases rather than individual statements, and
  precede each phase with an unnumbered comment stating its intent and
  non-obvious rationale. Explain other non-obvious logic beside the lines that
  implement it. Put one blank line before a body comment except immediately
  after an opening brace, and keep consecutive comment lines as one block.
- **Enforce usefulness and style:** Every comment must explain a purpose,
  contract, constraint, ownership rule, failure condition, or non-obvious
  reason. Remove code-by-code narration and do not add filler just to satisfy
  coverage rules. Follow local comment syntax, indentation, wrapping, and
  documentation format. Use plain ASCII and active, direct US English (using
  multiple sentences when clearer), preserving identifiers, API names,
  established abbreviations, tags, and intentional quotations.

### Interface versus implementation example

The doc-comment states caller-facing contracts, while body comments explain
internal sequencing verified against the implementation:

```c
/**
 * Change the device mode, preserving whether processing is enabled.
 * The caller must serialize access and supply a supported mode.
 */
void device_set_mode(device_t *device, device_mode_t mode) {
    // Pause processing so no work observes a partially configured device.
    bool was_enabled = device_is_enabled(device);
    device_disable(device);

    // Apply the mode before restoring the caller's previous processing state.
    device_write_mode(device, mode);
    if (was_enabled) {
        device_enable(device);
    }
}
```

## Apply and report

- Edit only documentation, comments, and formatting whitespace without changing
  executable behavior (a language docstring may update documentation metadata).
  Preserve licenses, directives, annotations, and machine-significant comments.
- Omit unsupported rationale from comments. Report code defects or unresolved
  uncertainties separately with locations and evidence instead of fixing code
  or speculating.
- Run existing documentation checks when applicable, without building or running
  code tests solely for ordinary documentation edits. Complete the checklist
  below and stop once it passes rather than repeatedly polishing prose.
- Summarize substantive changes, state if no edit was needed, or show suggested
  text and note that no file changed when the target could not be edited.

### Final checklist

- [ ] Claims are supported by code or required domain evidence, and precise
  conditions, units, exceptions, and limitations are preserved.
- [ ] Interface contracts are at declarations, and implementation explanations
  are beside the relevant code.
- [ ] Existing and newly added documentation is clear to a developer familiar
  with the language but not this code.
- [ ] Comments add useful information without filler, code narration, or
  unnecessary repetition.
- [ ] Changes stay within scope and affect only documentation and its formatting,
  preserving executable behavior and machine-significant comments.
