# shellcheck shell=bash
# Select only the requested Apple frameworks. Shared by the standalone
# and Google hosts and the host test compiler. No flag starts a service.
apple_features() {
    local list="$1" feature seen=","
    local names=(camera microphone audio screen location bluetooth contacts calendar spotlight icloud hotkeys)
    local chosen=()
    APPLE_FLAGS=()
    if [ "${HIRSEL_PHOTO_LIBRARY:-false}" = true ]; then APPLE_FLAGS+=(-DHIRSEL_PHOTO_LIBRARY); fi
    # macOS ships Bash 3.2, where expanding an empty array trips nounset.
    if [ -z "$list" ]; then return 0; fi
    if [ "$list" = all ]; then
        chosen=("${names[@]}")
    else
        if [[ "$list" = *, || "$list" = ,* || "$list" = *,,* || "$list" = *[!a-z,]* ]]; then
            echo "Invalid Apple service list. Choose comma-separated names from ${names[*]}." >&2
            return 2
        fi
        IFS=, read -r -a chosen <<< "$list"
    fi
    for feature in "${chosen[@]}"; do
        case " ${names[*]} " in
            *" $feature "*) ;;
            *) echo "Unknown Apple service: $feature (choose from ${names[*]})" >&2; return 2 ;;
        esac
        if [[ "$seen" = *",$feature,"* ]]; then
            echo "Duplicate Apple service: $feature" >&2
            return 2
        fi
        seen+="$feature,"
        APPLE_FLAGS+=("-DHIRSEL_$(printf '%s' "$feature" | tr '[:lower:]' '[:upper:]')")
    done
    APPLE_FLAGS+=(-DHIRSEL_EXTRA_SERVICES)
}
