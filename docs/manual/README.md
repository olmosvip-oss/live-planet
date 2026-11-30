# The manual and the license (PDFs in the download)

`manual.html` and `license.html` are the sources; the screenshots are in `img/` (drawn sharp with the demo
recorder's `snap`). To make the PDFs again after changing them:

```
cd docs/manual
CH="/Applications/Google Chrome.app/Contents/MacOS/Google Chrome"
"$CH" --headless=new --no-pdf-header-footer --virtual-time-budget=15000 --print-to-pdf="$PWD/Loopwright Manual.pdf" "file://$PWD/manual.html"
"$CH" --headless=new --no-pdf-header-footer --virtual-time-budget=15000 --print-to-pdf="$PWD/Loopwright License.pdf" "file://$PWD/license.html"
```

The release build copies both PDFs into Loopwright.zip. Keep the license in step with loop-wright.com/eula.
