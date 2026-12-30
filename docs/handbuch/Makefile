# Handbuch bauen: make (braucht texlive-latex-extra, texlive-lang-german, latexmk)
all: handbuch-de.pdf manual-en.pdf

%.pdf: %.tex $(wildcard *-de.tex *-en.tex) netz-de.tex mail-de.tex dienste-de.tex netz-en.tex mail-en.tex dienste-en.tex wac-de.tex wac-en.tex ice2kdoc.sty $(wildcard img/*.png)
	latexmk -pdf -interaction=nonstopmode -halt-on-error $<

clean:
	latexmk -C
.PHONY: all clean
