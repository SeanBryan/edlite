# edlite and third-party notices

edlite is licensed under the GNU General Public License, version 3
only (`GPL-3.0-only`). The full text is in [LICENSE](LICENSE).

## Artwork

The application icon is from the Tango Desktop Project. See
[ICON-LICENSE.md](packaging/icons/ICON-LICENSE.md) in the source tree or
`ICON-LICENSE.md` next to this notice in an installed package.

## Build and runtime dependencies

The dependencies below retain their upstream terms. Packaged runtime
libraries can include additional third-party components. See the notices
supplied with your package for those libraries.

| Dependency | Upstream terms |
| --- | --- |
| wxWidgets | [wxWindows Library Licence](https://wxwidgets.org/about/licence/) |
| GTK 3, used by the Linux build | [LGPL-2.1-or-later](https://docs.gtk.org/gtk3/) |
| Scintilla and Lexilla, used by `wxStyledTextCtrl` | [Scintilla, Lexilla, and SciTE license](https://www.scintilla.org/License.txt) |
| nlohmann/json | [MIT license and notices](https://json.nlohmann.me/home/license/) |
| PCRE2 | [PCRE2 license and notices](https://github.com/PCRE2Project/pcre2/blob/main/LICENCE.md) |
| zlib | [zlib license](https://zlib.net/zlib_license.html) |
| Hunspell, optional on Windows and Linux | [Hunspell licensing](https://github.com/hunspell/hunspell#license) |

Language servers, compilers, and dictionaries installed separately retain
the terms of their respective distributions.

## Unicode character data

The generated range table in `src/UnicodeWordRanges.h` groups contiguous
Unicode 15.0.0 character categories using Python's `unicodedata.category()`.
The C++ table is derived from the Unicode Character Database. Its data
retains the Unicode permission notice below. The C++ declarations are
covered by the edlite license.

[Unicode 15.0.0 data release](https://www.unicode.org/Public/15.0.0/ucd/ReadMe.txt)
· [Python 3.12 Unicode database](https://docs.python.org/3.12/library/unicodedata.html)
· [Unicode-DFS-2016](https://spdx.org/licenses/Unicode-DFS-2016.html)

```text
UNICODE, INC. LICENSE AGREEMENT - DATA FILES AND SOFTWARE

See Terms of Use <https://www.unicode.org/copyright.html>
for definitions of Unicode Inc.’s Data Files and Software.

NOTICE TO USER: Carefully read the following legal agreement.
BY DOWNLOADING, INSTALLING, COPYING OR OTHERWISE USING UNICODE INC.'S
DATA FILES ("DATA FILES"), AND/OR SOFTWARE ("SOFTWARE"),
YOU UNEQUIVOCALLY ACCEPT, AND AGREE TO BE BOUND BY, ALL OF THE
TERMS AND CONDITIONS OF THIS AGREEMENT.
IF YOU DO NOT AGREE, DO NOT DOWNLOAD, INSTALL, COPY, DISTRIBUTE OR USE
THE DATA FILES OR SOFTWARE.

COPYRIGHT AND PERMISSION NOTICE

Copyright © 1991-2022 Unicode, Inc. All rights reserved.
Distributed under the Terms of Use in https://www.unicode.org/copyright.html.

Permission is hereby granted, free of charge, to any person obtaining
a copy of the Unicode data files and any associated documentation
(the "Data Files") or Unicode software and any associated documentation
(the "Software") to deal in the Data Files or Software
without restriction, including without limitation the rights to use,
copy, modify, merge, publish, distribute, and/or sell copies of
the Data Files or Software, and to permit persons to whom the Data Files
or Software are furnished to do so, provided that either
(a) this copyright and permission notice appear with all copies
of the Data Files or Software, or
(b) this copyright and permission notice appear in associated
Documentation.

THE DATA FILES AND SOFTWARE ARE PROVIDED "AS IS", WITHOUT WARRANTY OF
ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE
WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
NONINFRINGEMENT OF THIRD PARTY RIGHTS.
IN NO EVENT SHALL THE COPYRIGHT HOLDER OR HOLDERS INCLUDED IN THIS
NOTICE BE LIABLE FOR ANY CLAIM, OR ANY SPECIAL INDIRECT OR CONSEQUENTIAL
DAMAGES, OR ANY DAMAGES WHATSOEVER RESULTING FROM LOSS OF USE,
DATA OR PROFITS, WHETHER IN AN ACTION OF CONTRACT, NEGLIGENCE OR OTHER
TORTIOUS ACTION, ARISING OUT OF OR IN CONNECTION WITH THE USE OR
PERFORMANCE OF THE DATA FILES OR SOFTWARE.

Except as contained in this notice, the name of a copyright holder
shall not be used in advertising or otherwise to promote the sale,
use or other dealings in these Data Files or Software without prior
written authorization of the copyright holder.
```
