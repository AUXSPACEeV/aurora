(signing)=
# Image Signing

This page explains how AURORA signs MCUboot images, which keys are used where,
and how CI handles them. For the commands you need to build with your own key,
see {ref}`Image signing <signing-keys>` in the getting started guide.

## How it works

Sysbuild builds MCUboot and the application with the same key. MCUboot gets the
public key built in, and `imgtool` signs the application, which gives
`zephyr.signed.bin`. MCUboot checks the signature before it installs an update
(for example over SMP with [`aurora_update.py`](tools/aurora_update.md)) and
again on every boot. It only boots images with a valid signature.

```{image} /img/signing_flow.drawio.svg
:alt: signing flow
```

| Option                                 | Meaning                                |
| -------------------------------------- | -------------------------------------- |
| `SB_CONFIG_BOOT_SIGNATURE_TYPE_*`      | Algorithm. Set per board in its `Kconfig.sysbuild`, `ECDSA_P256` for all boards with MCUboot. |
| `SB_CONFIG_BOOT_SIGNATURE_KEY_FILE`    | Private key (PEM). Defaults to MCUboot's sample key. |
| `CONFIG_BOOT_VALIDATE_SLOT0`           | MCUboot option: check the signature on every boot. Set in `sensor_board/sysbuild/mcuboot.conf`. |

What MCUboot does after a reset, on boards with two slots:

```{image} /img/signing_boot_decision.drawio.svg
:alt: boot decision
```

Boards without MCUboot (for example the RP2350 RISC-V build) are not signed.

MCUboot is not replaced by the SMP update, only by flashing it over USB or with
esptool. So the key cannot be changed or revoked in the field. If the private
key leaks, anyone can build firmware that your boards accept. MCUboot's sample
key is public, which is why the build warns when it is used
(`cmake/aurora_signing_check.cmake`).

```{note}
- **Older boards:** a board with a bootloader from before image signing still
  accepts any image. Flash the bootloader and the application once over USB.
- **USB access:** signing does not protect against someone who can flash the
  board over USB, because they can replace MCUboot itself.
```

## Which key is used where

| Build                           | Key                                                |
| ------------------------------- | -------------------------------------------------- |
| local `west build`              | MCUboot sample key, or your key with `-D`          |
| CI, `build.yml`, `abby.yml`     | development key from the secret `MCUBOOT_DEV_SIGNING_KEY` |
| CI, pull requests from forks    | MCUboot sample key                                 |
| CI, `release.yml` (`v*` tags)   | production key from the secret `MCUBOOT_REL_SIGNING_KEY` |

Use different keys for development and production. Boards that fly are flashed
with the bootloader of a release build.

## Creating a key

Create the key only once, with `imgtool keygen -k my-key.pem -t ecdsa-p256`,
and reuse it for all later builds. Do not generate a new key per build or per
release: every board only accepts images that were signed with the key of the
bootloader it was flashed with. For the production key, store it as a
secret (see below) and keep a backup.

## Checking an image

`imgtool verify` checks the signature against a public key:

```shell
openssl pkey -in my-key.pem -pubout -out my-key.pub.pem
imgtool verify -k my-key.pub.pem build/sensor_board/zephyr/zephyr.signed.bin
```

It prints "Image was correctly validated", or "No signature found for the given
key" if the image was signed with another key (for example the sample key).

(signing-ci)=
## Signing in CI

No key is stored in the repository. CI gets two keys as GitHub secrets, base64
encoded (`base64 -w0 my-key.pem`):

| Workflow                  | Secret                    | Where                          |
| ------------------------- | ------------------------- | ------------------------------ |
| `build.yml`, `abby.yml`   | `MCUBOOT_DEV_SIGNING_KEY` | repository secret              |
| `release.yml` (`v*` tags) | `MCUBOOT_REL_SIGNING_KEY`     | repository secret, production key |

```{image} /img/signing_ci_pipeline.drawio.svg
:alt: signing in CI
```

Both workflows use two shared actions:

- [`mcuboot-signing-key`](https://github.com/AUXSPACEeV/aurora/tree/main/.github/actions/mcuboot-signing-key)
  takes the secret, writes it to a private temporary file and returns the path.
  The workflow hands that path to the build with `-D` (`west build`) or `-x`
  (twister) and deletes the file at the end.
- [`mcuboot-verify-images`](https://github.com/AUXSPACEeV/aurora/tree/main/.github/actions/mcuboot-verify-images)
  runs after the build and checks every `zephyr.signed.bin` below a directory
  with `imgtool verify`, against the public key of the same secret. It fails if
  an image is signed with another key (for example the sample key), and if it
  finds no image at all.

- **Key lifetime:** the key file exists only from the key action until the
  verification. Both workflows delete it right after that, also when the build
  or the verification fails, so the later steps (tests, artifacts, upload) never
  see it. The key is not part of any artifact.
- **Missing key:** the workflows abort if the secret is empty. Only builds of
  forks, which cannot read secrets, use MCUboot's sample key instead and print a
  warning. Do not flash their images on flight hardware. Releases never use the
  sample key.
- **Protection:** a repository secret can be read by every workflow run in the
  repository, not only by release runs. Admins can restrict this later with a
  GitHub environment (required reviewers, tags only): add `environment:` to the
  `build` job of `release.yml` and move `MCUBOOT_REL_SIGNING_KEY` there.

Keep a backup of the production key outside of GitHub. Secrets cannot be read
back, and without the key you cannot sign updates for boards that are already
flashed.
