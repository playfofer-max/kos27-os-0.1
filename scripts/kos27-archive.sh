#!/bin/sh
# KOS27 v20.5 KOSRAR — Universal Archive Manager Engine (WinRAR Analog: ZIP/RAR/RAR5/7Z/TAR/ISO/CAB/DEB/APK)
export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
export LANG=C.UTF-8

CMD="${1:-}"
ARC="${2:-}"

lower_name() {
    printf '%s' "$1" | tr 'A-Z' 'a-z'
}

archive_stem() {
    b=$(basename "$1")
    case "$(lower_name "$b")" in
        *.tar.gz)  echo "${b%.*.*}" ;;
        *.tar.bz2) echo "${b%.*.*}" ;;
        *.tar.xz)  echo "${b%.*.*}" ;;
        *.tar.zst) echo "${b%.*.*}" ;;
        *.*)       echo "${b%.*}" ;;
        *)         echo "${b}_extracted" ;;
    esac
}

if [ "${CMD}" = "pack" ]; then
    DEST_ZIP="$2"
    SRC="$3"
    [ -e "${SRC}" ] || { echo "ERR|Файл или папка не найдены"; exit 1; }
    PARENT=$(dirname "${SRC}")
    BASE=$(basename "${SRC}")
    mkdir -p "$(dirname "${DEST_ZIP}")"
    if command -v zip >/dev/null 2>&1; then
        ( cd "${PARENT}" && zip -r -q "${DEST_ZIP}" -- "${BASE}" ) && { echo "OK|Создан архив: $(basename "${DEST_ZIP}")"; exit 0; }
    fi
    if command -v 7z >/dev/null 2>&1; then
        ( cd "${PARENT}" && 7z a -tzip -bso0 -bsp0 "${DEST_ZIP}" -- "${BASE}" ) && { echo "OK|Создан архив: $(basename "${DEST_ZIP}")"; exit 0; }
    fi
    echo "ERR|Ошибка создания ZIP-архива"
    exit 1
fi

[ -f "${ARC}" ] || { echo "ERR|Архив не найден"; exit 1; }
LOW=$(lower_name "${ARC}")

if [ "${CMD}" = "list" ]; then
    case "${LOW}" in
        *.tar|*.tar.gz|*.tgz|*.tar.bz2|*.tbz2|*.tar.xz|*.txz|*.tar.zst)
            tar -tvf "${ARC}" 2>/dev/null | awk '{
                t = (substr($1,1,1) == "d") ? "D" : "F";
                sz = $3 + 0;
                line = $0;
                for (i = 0; i < 5; i++) sub(/^[[:space:]]*[^[:space:]]+[[:space:]]+/, "", line);
                if (line != "") print t "|" sz "|" line;
            }' | head -n 200
            exit 0
            ;;
        *.rar)
            if command -v unrar >/dev/null 2>&1; then
                OUT=$(unrar lb "${ARC}" 2>/dev/null | head -n 200)
                if [ -n "${OUT}" ]; then
                    printf '%s\n' "${OUT}" | awk '{ t=(substr($0,length($0),1)=="/")?"D":"F"; print t "|0|" $0 }'
                    exit 0
                fi
            fi
            if command -v 7z >/dev/null 2>&1; then
                OUT=$(7z l -slt "${ARC}" 2>/dev/null | awk '
                    /^----------/ { in_body = 1; next; }
                    !in_body { next; }
                    /^Path = / { p = substr($0, 8); sz = 0; isd = 0; }
                    /^Size = / { sz = substr($0, 8) + 0; }
                    /^Folder = \+/ { isd = 1; }
                    /^$/ { if (p != "") { print (isd ? "D" : "F") "|" sz "|" p; p = ""; } }
                    END { if (p != "") print (isd ? "D" : "F") "|" sz "|" p; }
                ' | head -n 200)
                if [ -n "${OUT}" ]; then
                    printf '%s\n' "${OUT}"
                    exit 0
                fi
            fi
            if command -v unrar-free >/dev/null 2>&1; then
                unrar-free -t "${ARC}" 2>/dev/null | awk '
                    /^ [^-]/ { nm=$0; sub(/^ +/, "", nm); if (nm != "" && prev_sz != "") { print "F|" prev_sz "|" nm; prev_sz=""; next } }
                    /^[[:space:]]+[0-9]+[[:space:]]+/ { prev_sz=$1+0 }
                ' | head -n 200
                exit 0
            fi
            ;;
        *.cab)
            if command -v cabextract >/dev/null 2>&1; then
                cabextract -l "${ARC}" 2>/dev/null | awk -F'|' 'NF>=3 && $1 ~ /[0-9]+/ { gsub(/^[ \t]+|[ \t]+$/, "", $1); gsub(/^[ \t]+|[ \t]+$/, "", $3); print "F|" $1 "|" $3 }' | head -n 200
                exit 0
            fi
            ;;
    esac

    if command -v 7z >/dev/null 2>&1; then
        OUT=$(7z l -slt "${ARC}" 2>/dev/null | awk '
            /^----------/ { in_body = 1; next; }
            !in_body { next; }
            /^Path = / { p = substr($0, 8); sz = 0; isd = 0; }
            /^Size = / { sz = substr($0, 8) + 0; }
            /^Folder = \+/ { isd = 1; }
            /^$/ { if (p != "") { print (isd ? "D" : "F") "|" sz "|" p; p = ""; } }
            END { if (p != "") print (isd ? "D" : "F") "|" sz "|" p; }
        ' | head -n 200)
        if [ -n "${OUT}" ]; then
            printf '%s\n' "${OUT}"
            exit 0
        fi
    fi

    python3 - "${ARC}" << 'PYEOF'
import sys, zipfile
try:
    with zipfile.ZipFile(sys.argv[1], "r") as zf:
        for info in zf.infolist()[:200]:
            t = "D" if info.is_dir() else "F"
            print(f"{t}|{info.file_size}|{info.filename}")
except Exception:
    pass
PYEOF
    exit 0
fi

if [ "${CMD}" = "test" ]; then
    case "${LOW}" in
        *.tar|*.tar.gz|*.tgz|*.tar.bz2|*.tbz2|*.tar.xz|*.txz|*.tar.zst)
            tar -tf "${ARC}" >/dev/null 2>&1 && { echo "OK|Архив TAR проверен: ошибок нет!"; exit 0; }
            ;;
        *.rar)
            if command -v unrar >/dev/null 2>&1 && unrar t -inul "${ARC}" >/dev/null 2>&1; then
                echo "OK|Архив RAR проверен: ошибок нет!"; exit 0
            fi
            if command -v unrar-free >/dev/null 2>&1 && unrar-free -t "${ARC}" >/dev/null 2>&1; then
                echo "OK|Архив RAR проверен: ошибок нет!"; exit 0
            fi
            ;;
    esac
    if command -v 7z >/dev/null 2>&1 && 7z t -y "${ARC}" >/dev/null 2>&1; then
        echo "OK|Архив проверен: повреждений не обнаружено!"
        exit 0
    fi
    if command -v unzip >/dev/null 2>&1 && unzip -tqq "${ARC}" >/dev/null 2>&1; then
        echo "OK|ZIP-архив проверен: ошибок нет!"
        exit 0
    fi
    echo "ERR|Архив повреждён или защищён паролем"
    exit 1
fi


check_entry_safe() {
    case "$1" in
        /*|..|../*|*/..|*/../*) return 1 ;;
    esac
    return 0
}

check_archive_safe() {
    _a="$1"
    _l="$2"
    case "${_l}" in
        *.tar|*.tar.gz|*.tgz|*.tar.bz2|*.tbz2|*.tar.xz|*.txz|*.tar.zst)
            if tar -tf "${_a}" 2>/dev/null | grep -Eq '(^/|(^|/)\.\.(/|$))'; then return 1; fi
            ;;
        *.zip|*.apk|*.jar)
            if command -v unzip >/dev/null 2>&1; then
                if unzip -Z1 "${_a}" 2>/dev/null | grep -Eq '(^/|(^|/)\.\.(/|$))'; then return 1; fi
            elif command -v 7z >/dev/null 2>&1; then
                if 7z l -slt "${_a}" 2>/dev/null | awk -F' = ' '/^Path = /{print $2}' | grep -Eq '(^/|(^|/)\.\.(/|$))'; then return 1; fi
            fi
            ;;
        *.rar)
            if command -v unrar >/dev/null 2>&1; then
                if unrar lb "${_a}" 2>/dev/null | grep -Eq '(^/|(^|/)\.\.(/|$))'; then return 1; fi
            elif command -v 7z >/dev/null 2>&1; then
                if 7z l -slt "${_a}" 2>/dev/null | awk -F' = ' '/^Path = /{print $2}' | grep -Eq '(^/|(^|/)\.\.(/|$))'; then return 1; fi
            elif command -v unrar-free >/dev/null 2>&1; then
                if unrar-free -t "${_a}" 2>/dev/null | awk '/^ [^-]/{sub(/^ +/,""); print}' | grep -Eq '(^/|(^|/)\.\.(/|$))'; then return 1; fi
            fi
            ;;
        *.cab)
            if command -v cabextract >/dev/null 2>&1; then
                if cabextract -l "${_a}" 2>/dev/null | awk -F'|' 'NF>=3{gsub(/^[ \t]+|[ \t]+$/, "", $3); print $3}' | grep -Eq '(^/|(^|/)\.\.(/|$))'; then return 1; fi
            fi
            ;;
        *)
            if command -v 7z >/dev/null 2>&1; then
                if 7z l -slt "${_a}" 2>/dev/null | awk -F' = ' '/^Path = /{print $2}' | grep -Eq '(^/|(^|/)\.\.(/|$))'; then return 1; fi
            fi
            ;;
    esac
    return 0
}

if [ "${CMD}" = "extract" ]; then
    if ! check_archive_safe "${ARC}" "${LOW}"; then
        echo "ERR|Опасные пути (../ или /) внутри архива — распаковка отменена"
        exit 1
    fi
    BASE_DEST="${3:-/var/lib/kos27/drive_c/Zagruzki}"
    STEM=$(archive_stem "${ARC}")
    OUT="${BASE_DEST}/${STEM}"
    mkdir -p "${OUT}"

    case "${LOW}" in
        *.tar|*.tar.gz|*.tgz|*.tar.bz2|*.tbz2|*.tar.xz|*.txz|*.tar.zst)
            tar -xf "${ARC}" -C "${OUT}" >/dev/null 2>&1 && { echo "OK|${OUT}"; exit 0; }
            ;;
        *.rar)
            if command -v unrar >/dev/null 2>&1 && unrar x -o+ -inul "${ARC}" "${OUT}/" >/dev/null 2>&1; then
                echo "OK|${OUT}"; exit 0
            fi
            if command -v unrar-free >/dev/null 2>&1 && check_archive_safe "${ARC}" "${LOW}" && unrar-free -x -f "${ARC}" "${OUT}" >/dev/null 2>&1; then
                echo "OK|${OUT}"; exit 0
            fi
            ;;
        *.cab)
            if command -v cabextract >/dev/null 2>&1 && cabextract -q -d "${OUT}" "${ARC}" >/dev/null 2>&1; then
                echo "OK|${OUT}"; exit 0
            fi
            ;;
        *.zip|*.apk|*.jar)
            if command -v unzip >/dev/null 2>&1 && unzip -o -qq "${ARC}" -d "${OUT}" >/dev/null 2>&1; then
                echo "OK|${OUT}"; exit 0
            fi
            ;;
    esac

    if command -v 7z >/dev/null 2>&1 && 7z x -y -o"${OUT}" "${ARC}" >/dev/null 2>&1; then
        echo "OK|${OUT}"
        exit 0
    fi
    echo "ERR|Не удалось распаковать архив (возможно, пароль или повреждён)"
    exit 1
fi

if [ "${CMD}" = "extract-one" ]; then
    ENTRY="$3"
    OUT="${4:-/tmp/kos27_rar_view}"
    mkdir -p "${OUT}"
    [ -n "${ENTRY}" ] || { echo "ERR|Не выбран файл"; exit 1; }
    if ! check_entry_safe "${ENTRY}"; then
        echo "ERR|Опасный путь файла (../ или /) — извлечение запрещено"
        exit 1
    fi

    case "${LOW}" in
        *.tar|*.tar.gz|*.tgz|*.tar.bz2|*.tbz2|*.tar.xz|*.txz|*.tar.zst)
            if tar -xf "${ARC}" -C "${OUT}" -- "${ENTRY}" >/dev/null 2>&1 && [ -f "${OUT}/${ENTRY}" ]; then
                echo "OK|${OUT}/${ENTRY}"; exit 0
            fi
            ;;
        *.rar)
            if command -v unrar >/dev/null 2>&1 && unrar x -o+ -inul "${ARC}" "${ENTRY}" "${OUT}/" >/dev/null 2>&1 && [ -f "${OUT}/${ENTRY}" ]; then
                echo "OK|${OUT}/${ENTRY}"; exit 0
            fi
            ;;
        *.zip|*.apk|*.jar)
            if command -v 7z >/dev/null 2>&1 && 7z x -y -o"${OUT}" "${ARC}" -- "${ENTRY}" >/dev/null 2>&1 && [ -f "${OUT}/${ENTRY}" ]; then
                echo "OK|${OUT}/${ENTRY}"; exit 0
            fi
            ESC_ENT=$(printf '%s' "${ENTRY}" | sed 's/\[/\\[/g; s/\]/\\]/g; s/\*/\\*/g; s/?/\\?/g')
            if command -v unzip >/dev/null 2>&1 && unzip -o -qq "${ARC}" "${ESC_ENT}" -d "${OUT}" >/dev/null 2>&1 && [ -f "${OUT}/${ENTRY}" ]; then
                echo "OK|${OUT}/${ENTRY}"; exit 0
            fi
            ;;
    esac

    if command -v 7z >/dev/null 2>&1 && 7z x -y -o"${OUT}" "${ARC}" -- "${ENTRY}" >/dev/null 2>&1; then
        if [ -f "${OUT}/${ENTRY}" ]; then
            echo "OK|${OUT}/${ENTRY}"; exit 0
        fi
    fi
    if command -v unrar-free >/dev/null 2>&1 && unrar-free -x -f "${ARC}" "${OUT}" >/dev/null 2>&1; then
        if [ -f "${OUT}/${ENTRY}" ]; then
            echo "OK|${OUT}/${ENTRY}"; exit 0
        fi
    fi
    echo "ERR|Не удалось извлечь выбранный файл"
    exit 1
fi

echo "ERR|Неизвестная команда KOSRAR"
exit 1
