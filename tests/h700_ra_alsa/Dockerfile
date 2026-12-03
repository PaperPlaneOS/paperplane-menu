# The RG SP RetroArch ALSA sleep test (tests/run_h700_ra_alsa_sleep.sh): QEMU (TCG) and Debian
# trixie's arm64 kernel, whose snd-aloop module gives a kernel PCM with SNDRV_PCM_INFO_RESUME that
# a system sleep suspends, as PaperPlane's H700 kernel suspends the RG SP's codec PCM. On top of the
# shared build environment (scripts/trixie_env.sh): the same snapshot, the same alsa-lib
# (libasound2t64 1.2.14-1+deb13u1, the RG SP's pinned one), gcc for the test program.
FROM paperplane-menu-trixie:trixie-20261101T000000Z-08fb940309a6
RUN set -eux; \
    apt-get update -qq; \
    apt-get install -y --no-install-recommends -qq \
      qemu-system-arm linux-image-arm64 busybox-static cpio xz-utils kmod; \
    rm -rf /var/lib/apt/lists/*
