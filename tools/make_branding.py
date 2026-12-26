"""Writes the ViiSports Resort SVG branding (original artwork). Run from the repository root: python tools/make_branding.py"""

import os

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "docs", "public", "branding")

def mark():
    return '''<defs>
    <linearGradient id="sky" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0" stop-color="#fdc45d"/><stop offset="0.55" stop-color="#5cc4ea"/><stop offset="1" stop-color="#0083af"/>
    </linearGradient>
    <clipPath id="tile"><rect width="1024" height="1024" rx="220"/></clipPath>
  </defs>
  <g clip-path="url(#tile)">
    <rect width="1024" height="1024" fill="url(#sky)"/>
    <circle cx="737" cy="266" r="165" fill="#fdea96"/>
    <g fill="none" stroke="#fff" stroke-width="24">
      <path d="M-10 712 C60 730 100 742 170 732 C250 718 300 694 370 700 C450 712 560 746 650 734 C730 724 790 692 880 698 C940 702 990 718 1034 724"/>
      <path d="M-10 830 C70 842 140 824 210 808 C300 790 360 804 440 826 C540 852 610 836 700 814 C790 792 850 800 920 818 C970 828 1000 834 1034 836"/>
    </g>
    <path d="M163 184 H369 L512 613 L655 184 H861 L604 881 H420 Z" fill="#fff"/>
    <circle cx="512" cy="369" r="67" fill="#ff8020"/>
  </g>'''

FONT = "font-family=\"'Trebuchet MS', 'Segoe UI', Verdana, sans-serif\" font-weight=\"700\""

def svg(w, h, body):
    return f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {w} {h}" width="{w}" height="{h}" role="img" aria-label="ViiSports Resort">\n{body}\n</svg>\n'

def wordmark(main, sub):
    return svg(900, 220, f'''<g transform="translate(10 10) scale(0.1953)">{mark()}</g>
  <text x="240" y="120" {FONT} font-size="104" fill="{main}">ViiSports</text>
  <text x="244" y="190" {FONT} font-size="62" letter-spacing="14" fill="{sub}">RESORT</text>''')

banner = svg(1280, 640, f'''<rect width="1280" height="640" fill="#0b2a3a"/>
  <circle cx="1120" cy="90" r="190" fill="#fdc45d" opacity="0.16"/>
  <path d="M0 540 C160 500 300 580 470 544 C640 508 760 570 940 540 C1090 516 1190 548 1280 532 V640 H0 Z" fill="#0083af" opacity="0.55"/>
  <path d="M0 586 C190 556 330 616 520 588 C710 560 860 612 1040 590 C1150 576 1220 590 1280 582 V640 H0 Z" fill="#5cc4ea" opacity="0.45"/>
  <g transform="translate(90 150) scale(0.3125)">{mark()}</g>
  <text x="460" y="290" {FONT} font-size="132" fill="#fff">ViiSports</text>
  <text x="466" y="372" {FONT} font-size="70" letter-spacing="18" fill="#fdc45d">RESORT</text>
  <text x="466" y="440" {FONT} font-size="30" fill="#bfe6f5">An unofficial VR recompilation. Written entirely by AI.</text>''')

files = {
    "mark.svg": svg(1024, 1024, mark()),
    "wordmark-light.svg": wordmark("#0b3f57", "#e2711d"),
    "wordmark-dark.svg": wordmark("#ffffff", "#fdc45d"),
    "banner.svg": banner,
}
for name, text in files.items():
    with open(os.path.join(OUT, name), "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
