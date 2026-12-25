# Credits

| Work | By | Licence |
| --- | --- | --- |
| [ihslib](https://github.com/mariotaku/ihslib), Steam's streaming protocol | Mariotaku | LGPL-3.0 |
| Pairing code in the ihslib patch, from [scaronni/ihslib](https://github.com/scaronni/ihslib) | Simone Caronni | LGPL-3.0 |
| Parts of the ihslib patch, from [Steam on Vita](https://vankash.de/steamonvita/) | vankash | LGPL-3.0, as changes to ihslib |
| [tailscale-vita](https://github.com/koalabuttz/tailscale-vita), the Tailscale client | koalabuttz | MIT, stated in its README |
| boringtun, included in tailscale-vita | Cloudflare | BSD-3-Clause |
| [protobuf-c](https://github.com/protobuf-c/protobuf-c) | Dave Benson and the protobuf-c authors | BSD-2-Clause |
| [libvita2d](https://github.com/xerpi/libvita2d) | xerpi | MIT |
| Opus | Xiph.Org and contributors | BSD-3-Clause |
| FreeType | The FreeType Project | FreeType licence |
| libpng, zlib | Their authors | libpng licence, zlib licence |
| libjpeg-turbo | The libjpeg-turbo project and the Independent JPEG Group | IJG and BSD-3-Clause |
| bzip2 | Julian Seward | bzip2 licence |
| Mbed TLS | The Mbed TLS contributors | Apache-2.0 or GPL-2.0-or-later, used here under Apache-2.0 |
| [VitaSDK](https://vitasdk.org), with newlib and pthread-embedded | The VitaSDK team and others | Several, LGPL-2.1 for pthread-embedded |
| Rust's standard library | The Rust project | MIT or Apache-2.0 |

The Rust libraries that tailscale-vita uses are listed in its `Cargo.lock`. Their licence texts,
and those of the works above, are in [THIRD-PARTY-LICENSES.txt](THIRD-PARTY-LICENSES.txt).

vankash's Steam on Vita showed that Steam streaming works well on this console, and VSL's author
used it before writing this. VSL has its own app code, screens and artwork.

How Steam expects its messages to be confirmed was learned from the notes and tests of
[tizen-steam-link](https://github.com/pebeto/tizen-steam-link) and
[nsteamlink](https://github.com/kxn/nsteamlink). No code was taken from them.
