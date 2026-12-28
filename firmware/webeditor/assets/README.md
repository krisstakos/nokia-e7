# Files you may add here

The editor can put newer versions of a few system files into a firmware. They belong to other people, so they are not in this
repository. Put a file here under the name below and its option appears; without it, the option stays hidden.

| File name | What | md5 |
|---|---|---|
| `wlanpdd_6.1.1.116.pdd` | Nokia's Wi-Fi driver update of January 2013 | `0ef68dbc5444337832d0181789c39a96` |
| `mbedtls_1.4.5_tls13.dll` | mbedTLS with TLS 1.3, from [shinovon/mbedtls-symbian](https://github.com/shinovon/mbedtls-symbian) | `642794148744d5bec62225b0cf093664` |
| `cacert_2026-11.pem` | Mozilla's list of certificate authorities, as published by [curl](https://curl.se/docs/caextract.html) | `49555e375bd61d74f1b5c466a503751f` |
| `goomconfig_delight.xml`, `oomconfig_delight.xml` | memory settings of the Delight firmware (`resource/`) | see `MEM_OPTS` in `components.py` |
