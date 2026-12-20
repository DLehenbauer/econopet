// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#import "common.typ": (
  chapter-heading-numbering,
  chapter-item-number,
  normalize-html-path,
  section-banner-at,
)

// Theme font files copied into the HTML bundle alongside manual.css.
#let theme-fonts = (
  "texgyreheros-regular.otf",
  "texgyreheros-bold.otf",
  "texgyreheros-italic.otf",
  "texgyreheros-bolditalic.otf",
  "RobotoMono-Regular.ttf",
  "RobotoMono-Bold.ttf",
  "OFL-RobotoMono.txt",
)

// Emits the responsive HTML bundle and its static theme assets (CSS and fonts).
#let render-html(meta, body) = {
  let full-title = meta.full-title
  let meta-paren = ()
  if meta.part-number != none { meta-paren.push(meta.part-number) }
  if meta.date != none { meta-paren.push(meta.date) }
  let footer-text = if meta-paren.len() > 0 {
    full-title + " (" + meta-paren.join(", ") + ")"
  } else {
    full-title
  }

  document("index.html", title: full-title, html.html({
    html.head({
      html.meta(charset: "utf-8")
      html.meta(
        name: "viewport",
        content: "width=device-width, initial-scale=1",
      )
      html.meta(name: "description", content: meta.description)
      html.meta(name: "color-scheme", content: "light dark")
      html.link(href: "assets/manual.css", rel: "stylesheet")
      html.title(full-title)
    })
    html.body({
      html.header(class: "manual-header", {
        html.a(href: "index.html", class: "manual-title", full-title)
        html.a(
          href: "downloads/" + meta.pdf-filename,
          class: "download-link",
          "Download PDF",
        )
      })
      html.main(class: "manual-content", {
        // Style native Typst elements cleanly for HTML without leaking HTML into content/.
        set heading(numbering: chapter-heading-numbering, supplement: [Chapter])
        set figure(numbering: chapter-item-number)
        set figure.caption(separator: ". ")

        // Valid heading hierarchy: h1 = cover, h2 = chapter/appendix, h3 = section, h4 = subsection, h5 = minor.
        show heading.where(level: 1): it => {
          counter(figure.where(kind: image)).update(0)
          counter(figure.where(kind: table)).update(0)
          html.header(class: "chapter-header", {
            html.p(
              class: "chapter-number",
              context section-banner-at(here()),
            )
            html.h2(class: "chapter-title", upper(it.body))
          })
        }
        show heading.where(level: 2): it => html.h3(class: "section-heading", upper(it.body))
        show heading.where(level: 3): it => html.h4(class: "subsection-heading", it.body)
        show heading.where(level: 4): it => html.h5(class: "minor-heading", it.body)

        // Preserve compact (tight) and double-spaced (loose) list styles for both + and - lists.
        show enum.where(tight: true): it => html.div(class: "list-compact", it)
        show enum.where(tight: false): it => html.div(class: "list-loose", it)
        show list.where(tight: true): it => html.div(class: "list-compact", it)
        show list.where(tight: false): it => html.div(class: "list-loose", it)

        // Wrap native tables for horizontal scrolling on narrow phone screens.
        show table: it => html.div(class: "table-wrap", it)

        // Render semantic callout figures as accessible aside callouts.
        show figure.where(kind: "callout"): it => {
          let kind = it.supplement.text
          html.aside(class: "callout callout-" + kind, {
            html.div(class: "callout-title", upper(kind))
            html.div(class: "callout-body", it.body)
          })
        }

        // Emit external image tags rather than inlining large PNGs as base64 data URIs.
        show image: it => html.img(
          src: normalize-html-path(it.source),
          alt: if it.alt != none { it.alt } else { "" },
        )

        // Cover hero.
        html.section(class: "cover-hero", {
          html.div(class: "cover-title-block", {
            html.div(class: "cover-rule", "")
            html.h1(class: "cover-main-title", meta.title-lines.join(" "))
            html.div(class: "cover-rule", "")
            if meta.subtitle != "" {
              html.p(class: "cover-subtitle", meta.subtitle)
              html.div(class: "cover-rule", "")
            }
            if meta.part-number != none {
              html.p(class: "cover-part-number", meta.part-number)
              html.div(class: "cover-rule", "")
            }
          })
          if meta.cover-photo != none {
            html.img(
              src: normalize-html-path(meta.cover-photo),
              alt: meta.cover-photo-alt,
              class: "cover-photo",
            )
          }
          if meta.logo != none {
            html.img(
              src: normalize-html-path(meta.logo),
              alt: meta.logo-alt,
              class: "cover-logo",
            )
          } else {
            html.div(class: "cover-stripes", {
              html.div(class: "cover-stripe-blue", "")
              html.div(class: "cover-stripe-red", "")
            })
          }
        })

        // Publication metadata block.
        if meta.part-number != none or meta.date != none or meta.publisher != none {
          html.section(class: "publication-info", {
            html.div({
              html.p(strong(if meta.subtitle != "" {
                meta.title + " - " + meta.subtitle
              } else {
                meta.title
              }))
              if meta.part-number != none { html.p(meta.part-number) }
              if meta.date != none { html.p(meta.date) }
            })
            if meta.title-logo != none or meta.publisher != none or meta.address.len() > 0 {
              html.div(class: "publication-publisher", {
                if meta.title-logo != none {
                  html.img(
                    src: normalize-html-path(meta.title-logo),
                    alt: meta.title-logo-alt,
                    class: "publication-logo",
                  )
                }
                html.div({
                  if meta.publisher != none { html.p(strong(upper(meta.publisher))) }
                  for line in meta.address {
                    html.p(line)
                  }
                })
              })
            }
          })
        }

        // Optional warranty disclaimer.
        if meta.disclaimer != none {
          html.section(class: "disclaimer", {
            html.h2(class: "disclaimer-heading", upper(meta.disclaimer.title))
            html.div(class: "disclaimer-body", meta.disclaimer.body)
          })
        }

        // Auto-generated Table of Contents, Illustrations, and Tables.
        html.section(class: "toc-section", {
          html.h2(class: "toc-heading", "TABLE OF CONTENTS")
          html.div(class: "toc-main", outline(title: none, depth: 3))
          context if query(figure.where(kind: image)).len() > 0 {
            html.h3(class: "toc-heading", "ILLUSTRATIONS")
            outline(title: none, target: figure.where(kind: image))
          }
          context if query(figure.where(kind: table)).len() > 0 {
            html.h3(class: "toc-heading", "TABLES")
            outline(title: none, target: figure.where(kind: table))
          }
        })

        // Main chapter prose.
        body

        // Back cover colophon.
        if meta.logo != none or meta.publisher != none {
          html.section(class: "back-cover", {
            if meta.logo != none {
              html.img(
                src: normalize-html-path(meta.logo),
                alt: meta.logo-alt,
                class: "cover-logo",
              )
            }
            if meta.publisher != none or meta.back-address.len() > 0 {
              html.p(class: "back-cover-address", {
                if meta.publisher != none {
                  meta.publisher
                  html.br()
                }
                meta.back-address.join(html.br())
              })
            }
          })
        }
      })
      html.footer(class: "manual-footer", footer-text)
    })
  }))

  asset(
    "assets/manual.css",
    read("manual.css", encoding: none),
  )
  for name in theme-fonts {
    asset(
      "assets/fonts/" + name,
      read("/assets/fonts/" + name, encoding: none),
    )
  }
}
