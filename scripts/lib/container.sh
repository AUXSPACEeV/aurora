#!/usr/bin/env bash
#
# Auxspace container management functions
#
# note: make sure logging is included before sourcing this script
#
# Author: Maximilian Stephan @ Auxspace e.V.
# Copyright (c) 2025-2026 Auxspace e.V.
#

# Name of the local image, and prefix of the container names
declare -r _CONTAINER_NAME="auxspace-avionics-builder"
declare -r _CONTAINER_LABEL="de.auxspace.aurora.fingerprint"
declare -r _CONTAINER_REPO="ghcr.io/auxspaceev/aurora"

# Can be set in the environment, in aurora.env, or with command line options.
# The remaining defaults are set in init_container_config.
CONTAINER_DIR="${CONTAINER_DIR:-"${THISDIR}/container"}"
CONTAINER_ENGINE="${CONTAINER_ENGINE:-}"
CONTAINER_TAG="${CONTAINER_TAG:-}"
REBUILD_CONTAINER_IMAGE="${REBUILD_CONTAINER_IMAGE:-0}"

# Additional arguments for creating the container, split at spaces
CONTAINER_RUNTIME_ARGS="${CONTAINER_RUNTIME_ARGS:-}"

# Any other value than 0 disables the interactive terminal
AURORA_CI_BUILD="${AURORA_CI_BUILD:-0}"

# Choose docker or podman, and make sure that it can be used.
function select_container_engine() {
    if [ -z "$CONTAINER_ENGINE" ]; then
        if command -v docker > /dev/null 2>&1; then
            CONTAINER_ENGINE="docker"
        elif command -v podman > /dev/null 2>&1; then
            CONTAINER_ENGINE="podman"
        else
            log_err "Neither docker nor podman is installed."
            return 1
        fi
    fi

    case "$CONTAINER_ENGINE" in
        docker | podman) ;;
        *)
            log_err "Unknown container engine: $CONTAINER_ENGINE"
            return 1
            ;;
    esac

    if ! command -v "$CONTAINER_ENGINE" > /dev/null 2>&1; then
        log_err "$CONTAINER_ENGINE is not installed."
        return 1
    fi

    # Some distros provide a docker command that is actually podman
    if [ "$CONTAINER_ENGINE" = "docker" ] \
        && docker --version 2> /dev/null | grep -qi podman; then
        log_debug "The docker command is podman."
        CONTAINER_ENGINE="podman"
    fi

    if ! "$CONTAINER_ENGINE" ps -q > /dev/null 2>&1; then
        log_err "Cannot use $CONTAINER_ENGINE. Is it running, and are you" \
            "allowed to use it? Check with '$CONTAINER_ENGINE ps'."
        return 1
    fi
}

# Set everything that depends on the command line options.
function init_container_config() {
    local host_arch

    if [ "$(id -u)" -eq 0 ]; then
        log_err "Do not run this script as root or with sudo. Files in the" \
            "workspace would belong to root."
        log_err "To use docker without sudo, see" \
            "https://docs.docker.com/engine/install/linux-postinstall/"
        return 1
    fi

    case "$ZEPHYR_WORKSPACE" in
        *:*)
            log_err "The workspace path must not contain a colon:" \
                "$ZEPHYR_WORKSPACE"
            return 1
            ;;
    esac

    if [ ! -f "$CONTAINER_DIR/entrypoint" ]; then
        log_err "Not a container directory: $CONTAINER_DIR"
        return 1
    fi

    # Custom container directories do not need a version file
    if [ -z "$CONTAINER_TAG" ]; then
        if ! CONTAINER_TAG="$(cat "$CONTAINER_DIR/version")"; then
            log_err "No container version found. Use --container-tag."
            return 1
        fi
    fi

    host_arch="${DISTRO_ARCH:-"$(uname -m)"}"
    case "$host_arch" in
        x86_64 | amd64)
            DISTRO_ARCH="x86_64"
            ;;
        aarch64 | arm64)
            DISTRO_ARCH="arm64"
            ;;
        *)
            log_err "Unsupported architecture: $host_arch"
            return 1
            ;;
    esac

    select_container_engine || return 1

    CONTAINER_BASE_IMAGE="${_CONTAINER_REPO}:${CONTAINER_TAG}"
    CONTAINER_IMAGE="localhost/${_CONTAINER_NAME}:${CONTAINER_TAG}"

    # One container per workspace: it only has access to the workspace it was
    # created for.
    CONTAINER_NAME="${_CONTAINER_NAME}-$(
        printf '%s' "$ZEPHYR_WORKSPACE" | cksum | cut -d ' ' -f 1)"
}

function image_exists() {
    "$CONTAINER_ENGINE" image inspect "$1" > /dev/null 2>&1
}

function container_exists() {
    "$CONTAINER_ENGINE" container inspect "$1" > /dev/null 2>&1
}

function container_is_running() {
    [ "$("$CONTAINER_ENGINE" container inspect \
        --format '{{.State.Running}}' "$1" 2> /dev/null)" = "true" ]
}

function build_base_image() {
    log_info "Building '$CONTAINER_BASE_IMAGE' ..."

    DOCKER_BUILDKIT=1 "$CONTAINER_ENGINE" build \
        --build-arg "PUID=$(id -u)" \
        --build-arg "PGID=$(id -g)" \
        --tag "$CONTAINER_BASE_IMAGE" \
        --file "$CONTAINER_DIR/Dockerfile_$DISTRO_ARCH" \
        "$CONTAINER_DIR"
}

# Make sure that the development image exists: use the local one, pull it, or
# build it.
function ensure_base_image() {
    if [ "$REBUILD_CONTAINER_IMAGE" = "1" ]; then
        build_base_image
    elif image_exists "$CONTAINER_BASE_IMAGE"; then
        log_debug "Image '$CONTAINER_BASE_IMAGE' already exists."
    else
        log_info "Pulling '$CONTAINER_BASE_IMAGE'. This can take a while ..."
        if ! "$CONTAINER_ENGINE" pull "$CONTAINER_BASE_IMAGE"; then
            log_warn "Could not pull '$CONTAINER_BASE_IMAGE'." \
                "Building it instead, which takes even longer."
            build_base_image
        fi
    fi
}

# Build the local layer (see Dockerfile_user), unless it is up to date.
function ensure_user_image() {
    local dockerfile="$THISDIR/container/Dockerfile_user"
    local base_id fingerprint current

    base_id="$("$CONTAINER_ENGINE" image inspect --format '{{.Id}}' \
        "$CONTAINER_BASE_IMAGE")" || return 1
    fingerprint="$({
        echo "$base_id $(id -u) $(id -g)"
        cat "$dockerfile" "$CONTAINER_DIR/entrypoint"
    } | cksum | cut -d ' ' -f 1)"
    current="$("$CONTAINER_ENGINE" image inspect \
        --format "{{index .Config.Labels \"$_CONTAINER_LABEL\"}}" \
        "$CONTAINER_IMAGE" 2> /dev/null || true)"

    if [ "$current" = "$fingerprint" ]; then
        log_debug "Image '$CONTAINER_IMAGE' is up to date."
        return 0
    fi

    log_info "Adapting the image to your user ..."
    DOCKER_BUILDKIT=1 "$CONTAINER_ENGINE" build --quiet \
        --build-arg "BASE_IMAGE=$CONTAINER_BASE_IMAGE" \
        --build-arg "PUID=$(id -u)" \
        --build-arg "PGID=$(id -g)" \
        --label "$_CONTAINER_LABEL=$fingerprint" \
        --tag "$CONTAINER_IMAGE" \
        --file "$dockerfile" \
        "$CONTAINER_DIR" > /dev/null
}

function ensure_images() {
    ensure_base_image && ensure_user_image
}

function create_container() {
    local -a args

    args=(
        --detach
        --name "$CONTAINER_NAME"
        --user builder
        --volume "$ZEPHYR_WORKSPACE:$ZEPHYR_WORKSPACE:rw"
        --workdir "$AURORA_APPLICATION_DIR"
        --entrypoint /bin/bash
    )

    if [ "$CONTAINER_ENGINE" = "podman" ]; then
        args+=(--userns=keep-id)
    fi

    # Otherwise, SELinux denies access to the workspace
    if [ "$(getenforce 2> /dev/null || true)" = "Enforcing" ]; then
        args+=(--security-opt label=disable)
    fi

    log_info "Creating container '$CONTAINER_NAME' ..."

    # The container only waits. Every command is started with exec, so that
    # the first one behaves just like all others. The trap makes it stop
    # immediately.
    # shellcheck disable=SC2086 # CONTAINER_RUNTIME_ARGS has to be split
    "$CONTAINER_ENGINE" run "${args[@]}" $CONTAINER_RUNTIME_ARGS \
        "$CONTAINER_IMAGE" \
        -c 'trap "exit 0" TERM INT; sleep infinity & wait' > /dev/null
}

function warn_if_outdated() {
    local used current

    used="$("$CONTAINER_ENGINE" container inspect \
        --format '{{.Image}}' "$CONTAINER_NAME")"
    current="$("$CONTAINER_ENGINE" image inspect \
        --format '{{.Id}}' "$CONTAINER_IMAGE")"

    if [ "${used#sha256:}" != "${current#sha256:}" ]; then
        log_warn "The container still uses an older image. To update it, run" \
            "'$0 container rm'. This discards everything you have installed" \
            "in it, but not your workspace."
    fi
}

function start_container() {
    if ! container_exists "$CONTAINER_NAME"; then
        ensure_images && create_container
    else
        # Keep using the existing container, even if a newer image is not
        # available, e.g. without an internet connection.
        if [ "$REBUILD_CONTAINER_IMAGE" = "1" ] \
            || image_exists "$CONTAINER_BASE_IMAGE"; then
            ensure_images || return 1
            warn_if_outdated
        else
            log_warn "Image '$CONTAINER_BASE_IMAGE' is missing, so the" \
                "container may be outdated. To get it, run" \
                "'$0 container build'."
        fi

        if ! container_is_running "$CONTAINER_NAME"; then
            log_info "Starting container '$CONTAINER_NAME' ..."
            "$CONTAINER_ENGINE" start "$CONTAINER_NAME" > /dev/null
        fi
    fi
}

function stop_container() {
    if container_is_running "$CONTAINER_NAME"; then
        log_info "Stopping container '$CONTAINER_NAME' ..."
        "$CONTAINER_ENGINE" stop "$CONTAINER_NAME" > /dev/null
    else
        log_info "Container '$CONTAINER_NAME' is not running."
    fi
}

function remove_container() {
    if container_exists "$CONTAINER_NAME"; then
        stop_container || return 1
        log_info "Removing container '$CONTAINER_NAME' ..."
        "$CONTAINER_ENGINE" container rm "$CONTAINER_NAME" > /dev/null
    else
        log_info "Container '$CONTAINER_NAME' does not exist."
    fi
}

# Never forced: the images may be used by the container of another workspace.
function remove_images() {
    local image

    remove_container || return 1

    for image in "$CONTAINER_IMAGE" "$CONTAINER_BASE_IMAGE"; do
        if image_exists "$image"; then
            log_info "Removing image '$image' ..."
            if ! "$CONTAINER_ENGINE" image rm "$image" > /dev/null; then
                log_err "Could not remove '$image'. It may be used by the" \
                    "container of another workspace."
                return 1
            fi
        fi
    done
}

# Run a command of the entrypoint in the container. Replaces this process, so
# that the exit code of the command is returned.
function exec_in_container() {
    local -a flags

    # -i keeps pipes such as 'echo ls | run.sh shell' working. Builds must not
    # read from stdin, e.g. when they are called in a loop.
    flags=(--workdir "$AURORA_APPLICATION_DIR")
    if [ "$AURORA_CI_BUILD" = "0" ] && [ -t 0 ] && [ -t 1 ]; then
        flags+=(--interactive --tty)
    else
        case "$1" in
            shell | exec)
                flags+=(--interactive)
                ;;
            menuconfig)
                log_err "menuconfig needs an interactive terminal."
                return 1
                ;;
        esac
    fi

    start_container || return 1

    exec "$CONTAINER_ENGINE" exec "${flags[@]}" \
        --env "AURORA_APPLICATION_DIR=$AURORA_APPLICATION_DIR" \
        --env "ZEPHYR_APPLICATION=$ZEPHYR_APPLICATION" \
        --env "ZEPHYR_BOARD=$ZEPHYR_BOARD" \
        --env "ZEPHYR_WORKSPACE=$ZEPHYR_WORKSPACE" \
        "$CONTAINER_NAME" /sbin/entrypoint "$@"
}

function do_container() {
    case "$1" in
        build)
            ensure_images
            ;;
        rm)
            remove_container
            ;;
        rmi)
            remove_images
            ;;
        run | start)
            start_container
            ;;
        stop)
            stop_container
            ;;
        *)
            log_err "Container command \"$1\" is invalid."
            return 1
            ;;
    esac
}
