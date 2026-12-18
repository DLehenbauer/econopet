# Assembly Guide Writing Style

When writing or editing English prose for the EconoPET Assembly Guide, match the
tone, voice, and writing style of Commodore's 1981 *CBM Expansion Memory Board
User's Guide* (Part Number 324008). Also follow the shared manual rules in
[docs/manual.new/AGENTS.md](../AGENTS.md).

## Tone and Register

- Write in a formal, calm, matter-of-fact technical register.
- Be authoritative, objective, and direct. Let precise facts carry the prose.
- Assume a technically capable reader who does not need basic concepts explained
  in conversational terms, but still requires exact part numbers, board
  markings, orientations, and physical clearances.
- Avoid contractions (`is not`, `do not`, `cannot`, `may not` rather than
  `isn't`, `don't`, `can't`).
- Avoid marketing adjectives, enthusiasm, humor, exclamation marks, rhetorical
  questions, and chatty transitions (`Now let's`, `Next up`, `Just go ahead`,
  `Pro tip`, `Don't worry`).

## Voice and Perspective

- Never use first-person pronouns (`I`, `we`, `our`).
- Use third-person declarative sentences in descriptive and architectural
  sections, making the hardware, board, component, or system the grammatical
  subject.
  - Good: "The EconoPET mainboard replaces the original PET logic board and
    connects to the display, keyboard, and power supply."
  - Avoid: "You'll find that your new board easily drops right in."
- Use passive voice naturally when hardware state, mounting, or constraints are
  the focus (`is mounted in`, `is connected to`, `is keyed`, `is intentionally
  omitted`, `is accomplished`).
- Use direct second-person imperative for every procedural step, inspection, and
  handling instruction (`Inspect`, `Remove`, `Insert`, `Connect`, `Verify`,
  `Ensure that`, `Be sure`).
- When referring to the reader in explanatory prose, prefer impersonal phrasing
  or neutral third-person nouns (`the builder`, `the user`) rather than casual
  second-person commentary. Keep all third-person references gender-neutral.

## Sentences and Paragraphs

- Keep sentences short to medium length, with one clear fact or action per
  sentence.
- Keep paragraphs short and focused (typically one to four sentences).
- Use consistent, parallel phrasing across sibling descriptions, list items, and
  specification entries.
  - Example: Start every pin, jumper, or switch description with the same
    grammatical pattern (`When set to ON, ... When set to OFF, ...`).
- Use parentheses (not dashes) for brief clarifications, and avoid semicolons
  and non-ASCII punctuation.

## Chapter and Section Structure

- Open each chapter with a brief introductory paragraph (one to two sentences)
  stating what the chapter covers (for example, "The following sections describe
  the tools and procedures required to assemble the EconoPET mainboard.").
- In the opening chapter, summarize the scope of the manual and outline how the
  chapters are organized.
- State prerequisites up front before procedures: list required tools, parts,
  files, or related documents before the numbered steps that use them.
- Introduce every list with a complete lead-in sentence ending in a colon (for
  example, "The following tools are required to assemble the board:").

## Procedural Writing

- Reference the relevant figure or table before starting a procedure (for
  example, "Referring to Figure 2-1, use the following procedure to...").
- Write one concrete action per numbered step, beginning with a clear verb (or
  a brief tool/precondition phrase such as "Using needle-nose pliers, remove..."
  or "Before applying power, verify...").
- Name the exact tool, part, connector designator, silkscreen marking, and
  required orientation in the step itself (for example, "Insert the 40-pin DIP
  socket into location U1. Ensure that the notch aligns with the silkscreen
  marking.").
- Specify physical care plainly ("Gently lower...", "Tighten securely...").
- Place fit checks and verification steps inline at the exact point where the
  builder must check alignment or continuity before continuing.
- State the consequence of an error plainly and without drama ("Failure to
  align the connector properly may result in damage to the board.").

## Callouts (`#warning` and `#note`)

- Use `#warning[...]` strictly for personal safety hazards or irreversible
  hardware damage. Place the warning immediately *before* the hazardous step.
  State the required precaution first in direct imperative, followed by the
  consequence in a plain declarative sentence.
  - Example: "Disconnect power from the computer and all peripherals before
    opening the case. Failure to heed this warning may result in electrical
    shock or damage to the equipment."
- Use `#note[...]` immediately *after* a step or paragraph to call out
  non-obvious physical details, intentional omissions, keying exceptions, or
  operational constraints.
  - Example: "Pin 3 and pin 4 of the power connector are intentionally removed
    for keying."
- Keep callouts concise (one to three factual sentences). Do not use callouts
  for casual advice or conversational tips.

## Technical Precision and Cross-References

- Use full, consistent hardware names ("the EconoPET mainboard", "the PET power
  connector", "the through-hole components") instead of vague pronouns when
  clarity benefits.
- Include exact identifiers: part numbers, connector and component designators,
  pin numbers, and numeric ranges.
- Write inclusive ranges in prose with `through` (for example, `pins 1 through
  9`, `addresses $8000 through $FFFF`).
- Refer to figures, tables, and sections explicitly and calmly (`See @fig-...`,
  `(see @tbl-...)`, `The paragraphs following it describe these items in
  detail.`).
