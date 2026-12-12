# Sonora

Sonora is a native Android music player built with rawdrawandroid and CNFA.
It includes three synthesized tracks, animated artwork, playback controls,
track navigation, and touch seeking.

Initialize the declared submodules and create a signing key:

```sh
git submodule update --init --recursive
make keystore
```

Build and install:

```sh
make clean all push run
```


