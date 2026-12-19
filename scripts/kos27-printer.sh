#!/bin/sh
# KOS27 v20.5 Printer & Scanner Manager — Specialized for Panasonic KX-MB1500 (CUPS + mccgdi + SANE)
# Usage:
#   kos27-printer.sh status
#   kos27-printer.sh auto-setup
#   kos27-printer.sh install-driver [archive_or_auto]
#   kos27-printer.sh print <file_path>
#   kos27-printer.sh test-page
#   kos27-printer.sh scan
#   kos27-printer.sh cancel-all
export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
export HOME=/var/lib/kos27
export LANG=ru_RU.UTF-8

CMD="${1:-status}"
QUEUE_DEFAULT="Panasonic_KX_MB1500"

ensure_cups_running() {
    modprobe usblp 2>/dev/null || true
    if command -v lpstat >/dev/null 2>&1 && lpstat -r 2>/dev/null | grep -qi "is running"; then
        return 0
    fi
    if command -v systemctl >/dev/null 2>&1; then
        systemctl start cups.service >/dev/null 2>&1 || true
    elif [ -x /usr/sbin/cupsd ]; then
        /usr/sbin/cupsd >/dev/null 2>&1 || true
    fi
    i=0
    while [ "$i" -lt 15 ]; do
        if command -v lpstat >/dev/null 2>&1 && lpstat -r 2>/dev/null | grep -qi "is running"; then
            return 0
        fi
        sleep 0.2
        i=$((i + 1))
    done
    return 1
}

find_kx1500_ppd() {
    for p in \
        /usr/share/cups/model/Panasonic/Panasonic-KX-MB1500*.ppd* \
        /usr/share/cups/model/Panasonic/*1500*.ppd* \
        /usr/share/cups/model/*KX-MB1500*.ppd* \
        /usr/share/ppd/Panasonic/*1500*.ppd* \
        /usr/share/ppd/*KX-MB1500*.ppd*; do
        if [ -r "${p}" ]; then
            echo "${p}"
            return 0
        fi
    done
    return 1
}

has_mccgdi_filter() {
    for f in /usr/lib/cups/filter/L_H0JDGCZAZ /usr/lib/cups/filter/rastertopanasonic* /usr/lib/cups/filter/*mccgdi*; do
        if [ -x "${f}" ]; then
            return 0
        fi
    done
    return 1
}

find_usb_printer_uri() {
    if command -v lpinfo >/dev/null 2>&1; then
        U=$(lpinfo -v 2>/dev/null | awk '$2 ~ /^usb:\/\/.*[Pp]anasonic/ {print $2; exit}')
        if [ -n "${U}" ]; then echo "${U}"; return 0; fi
        U=$(lpinfo -v 2>/dev/null | awk '$2 ~ /^usb:\/\// {print $2; exit}')
        if [ -n "${U}" ]; then echo "${U}"; return 0; fi
    fi
    return 1
}

has_panasonic_usb_hw() {
    if command -v lsusb >/dev/null 2>&1 && lsusb 2>/dev/null | grep -qi "04da:"; then
        return 0
    fi
    for lpdev in /dev/usb/lp*; do
        [ -e "${lpdev}" ] && return 0
    done
    return 1
}

find_driver_archive() {
    REQ="${1:-auto}"
    if [ "${REQ}" != "auto" ] && [ -f "${REQ}" ]; then
        echo "${REQ}"
        return 0
    fi
    for dir in \
        /usr/share/kos27/drivers \
        /var/lib/kos27/drive_c/Zagruzki \
        /var/lib/kos27/drive_c/Rabochiy_stol \
        /var/lib/kos27/drive_c \
        /media/kos27/D \
        /media/kos27/E \
        /media/kos27/F \
        /media/kos27/G; do
        [ -d "${dir}" ] || continue
        for f in "${dir}"/mccgdi*.tar.gz "${dir}"/mccgdi*.tgz "${dir}"/*KX-MB1500*.tar.gz "${dir}"/*MB1500*.tar.gz "${dir}"/panamfs*.tar.gz; do
            if [ -f "${f}" ]; then
                echo "${f}"
                return 0
            fi
        done
    done
    return 1
}

install_driver_archive() {
    ARC="$1"
    [ -f "${ARC}" ] || { echo "ERR|Архив драйвера mccgdi не найден"; return 1; }
    # Reject unsafe tar paths (absolute paths or .. traversal)
    if tar -tzf "${ARC}" 2>/dev/null | grep -Eq '(^/|(^|/)\.\.(/|$))'; then
        echo "ERR|Небезопасные пути внутри архива драйвера"
        return 1
    fi
    TMPD=$(mktemp -d /tmp/kos27_drv_XXXXXX)
    trap 'rm -rf "${TMPD}" 2>/dev/null || true' EXIT
    if ! tar -xzf "${ARC}" -C "${TMPD}" 2>/dev/null; then
        rm -rf "${TMPD}"
        echo "ERR|Не удалось распаковать архив $(basename "${ARC}")"
        return 1
    fi

    mkdir -p /usr/lib/cups/filter /usr/share/cups/model/Panasonic /usr/local/lib /etc/sane.d
    FLT_CNT=0
    PPD_CNT=0

    # Install CUPS filter binaries (whitespace-safe via temp manifest!)
    find "${TMPD}" -type f \( -name "L_H0JDGCZAZ" -o -name "rastertopanasonic*" -o -name "*mccgdi*" \) 2>/dev/null > "${TMPD}/.flts"
    while IFS= read -r flt; do
        [ -n "${flt}" ] || continue
        case "${flt}" in
            *.c|*.h|*.txt|*.sh|*.ppd|*.ppd.gz|*.so*|*.tar*) continue ;;
        esac
        bn=$(basename "${flt}")
        cp -f "${flt}" "/usr/lib/cups/filter/${bn}"
        chmod 755 "/usr/lib/cups/filter/${bn}"
        FLT_CNT=$((FLT_CNT + 1))
    done < "${TMPD}/.flts"

    # Install PPD model files (Panasonic-KX-MB1500.ppd etc.)
    find "${TMPD}" -type f \( -name "*.ppd" -o -name "*.ppd.gz" \) 2>/dev/null > "${TMPD}/.ppds"
    while IFS= read -r ppd; do
        [ -n "${ppd}" ] || continue
        bn=$(basename "${ppd}")
        cp -f "${ppd}" "/usr/share/cups/model/Panasonic/${bn}"
        chmod 644 "/usr/share/cups/model/Panasonic/${bn}"
        PPD_CNT=$((PPD_CNT + 1))
    done < "${TMPD}/.ppds"

    # Install bundled shared libraries (e.g. libmccgdi / libsane-panamfs) if present
    LIB_CNT=0
    find "${TMPD}" -type f -name "lib*.so*" 2>/dev/null > "${TMPD}/.libs"
    while IFS= read -r libf; do
        [ -n "${libf}" ] || continue
        bn=$(basename "${libf}")
        cp -f "${libf}" "/usr/local/lib/${bn}"
        chmod 644 "/usr/local/lib/${bn}"
        case "${bn}" in
            libsane-*.so*)
                mkdir -p /usr/lib/x86_64-linux-gnu/sane /etc/sane.d
                cp -f "${libf}" "/usr/lib/x86_64-linux-gnu/sane/${bn}"
                chmod 644 "/usr/lib/x86_64-linux-gnu/sane/${bn}"
                if [ -f /etc/sane.d/dll.conf ] && ! grep -qx "panamfs" /etc/sane.d/dll.conf 2>/dev/null; then
                    echo "panamfs" >> /etc/sane.d/dll.conf 2>/dev/null || true
                fi
                ;;
        esac
        LIB_CNT=$((LIB_CNT + 1))
    done < "${TMPD}/.libs"
    [ "${LIB_CNT}" -gt 0 ] && command -v ldconfig >/dev/null 2>&1 && ldconfig 2>/dev/null || true

    rm -rf "${TMPD}"
    trap - EXIT

    if [ "${FLT_CNT}" -eq 0 ] && [ "${PPD_CNT}" -eq 0 ]; then
        echo "ERR|В архиве $(basename "${ARC}") не найдены файлы фильтра/PPD"
        return 1
    fi

    if command -v systemctl >/dev/null 2>&1; then
        systemctl restart cups.service >/dev/null 2>&1 || true
    fi
    echo "OK|Установлен драйвер Panasonic (фильтры=${FLT_CNT}, PPD=${PPD_CNT})"
    return 0
}

do_auto_setup() {
    if ! ensure_cups_running; then
        echo "ERR|Служба печати CUPS не запущена"
        return 1
    fi

    # If mccgdi PPD/filter not yet installed, check if archive is already sitting in Zagruzki/USB!
    if ! find_kx1500_ppd >/dev/null 2>&1 || ! has_mccgdi_filter; then
        ARC=$(find_driver_archive auto 2>/dev/null || true)
        if [ -n "${ARC}" ]; then
            install_driver_archive "${ARC}" >/dev/null 2>&1 || true
        fi
    fi

    URI=$(find_usb_printer_uri 2>/dev/null || true)
    if [ -z "${URI}" ]; then
        if has_panasonic_usb_hw; then
            echo "ERR|USB-принтер обнаружен, но CUPS ещё не получил URI (переподключите USB-кабель)"
        else
            echo "ERR|Принтер Panasonic KX-MB1500 не подключён по USB (проверьте питание и кабель)"
        fi
        return 1
    fi

    PPD=$(find_kx1500_ppd 2>/dev/null || true)
    if [ -n "${PPD}" ] && has_mccgdi_filter; then
        if lpadmin -p "${QUEUE_DEFAULT}" -E -v "${URI}" -P "${PPD}" >/dev/null 2>&1; then
            cupsenable "${QUEUE_DEFAULT}" >/dev/null 2>&1 || true
            cupsaccept "${QUEUE_DEFAULT}" >/dev/null 2>&1 || true
            lpadmin -d "${QUEUE_DEFAULT}" >/dev/null 2>&1 || true
            echo "OK|Настроен Panasonic KX-MB1500 (драйвер mccgdi, ${URI})"
            return 0
        fi
    fi

    # Fallback: try IPP Everywhere / Generic PCL / PostScript if non-GDI USB printer is connected
    if lpadmin -p "${QUEUE_DEFAULT}" -E -v "${URI}" -m everywhere >/dev/null 2>&1 || \
       lpadmin -p "${QUEUE_DEFAULT}" -E -v "${URI}" -m drv:///sample.drv/generic.ppd >/dev/null 2>&1; then
        cupsenable "${QUEUE_DEFAULT}" >/dev/null 2>&1 || true
        cupsaccept "${QUEUE_DEFAULT}" >/dev/null 2>&1 || true
        lpadmin -d "${QUEUE_DEFAULT}" >/dev/null 2>&1 || true
        if [ -z "${PPD}" ]; then
            echo "WARN|Принтер подключён (${URI}), но для KX-MB1500 нужен архив mccgdi в C:\\Zagruzki"
        else
            echo "OK|Принтер настроен (${URI})"
        fi
        return 0
    fi

    echo "ERR|Не удалось создать очередь печати в CUPS (нужен драйвер mccgdi для KX-MB1500)"
    return 1
}

if [ "${CMD}" = "status" ]; then
    CUPS_OK=0
    if command -v lpstat >/dev/null 2>&1 && lpstat -r 2>/dev/null | grep -qi "is running"; then
        CUPS_OK=1
    fi
    DRV_OK=0
    if find_kx1500_ppd >/dev/null 2>&1 && has_mccgdi_filter; then
        DRV_OK=1
    fi
    USB_OK=0
    URI=$(find_usb_printer_uri 2>/dev/null || true)
    if [ -n "${URI}" ] || has_panasonic_usb_hw; then
        USB_OK=1
    fi
    DEF_PR=""
    if [ "${CUPS_OK}" -eq 1 ]; then
        DEF_PR=$(lpstat -d 2>/dev/null | awk -F': ' 'NF>=2{print $2; exit}' | tr -d '\r\n|' || true)
    fi
    JOBS=0
    if [ "${CUPS_OK}" -eq 1 ]; then
        JOBS=$(lpstat -o 2>/dev/null | wc -l | tr -d '[:space:]' || echo 0)
    fi

    if [ "${CUPS_OK}" -eq 0 ]; then
        SUM="CUPS не запущен — нажмите «Найти и настроить»"
    elif [ "${USB_OK}" -eq 1 ] && [ "${DRV_OK}" -eq 1 ] && [ -n "${DEF_PR}" ]; then
        SUM="Готов к печати: ${DEF_PR} (драйвер mccgdi OK)"
    elif [ "${USB_OK}" -eq 1 ] && [ "${DRV_OK}" -eq 0 ]; then
        SUM="USB найден, нужен драйвер mccgdi (положите .tar.gz в C:\\Zagruzki)"
    elif [ "${DRV_OK}" -eq 1 ]; then
        SUM="Драйвер KX-MB1500 установлен — подключите USB-кабель принтера"
    else
        SUM="CUPS активен. Подключите KX-MB1500 и установите драйвер mccgdi."
    fi

    printf 'META|%d|%d|%d|%s|%s|%s\n' "${CUPS_OK}" "${DRV_OK}" "${USB_OK}" "${DEF_PR}" "${JOBS}" "${SUM}"
    if [ -n "${URI}" ]; then
        printf 'DEV|%s|USB-принтер (Panasonic / USB)\n' "${URI}"
    elif has_panasonic_usb_hw; then
        printf 'DEV|usb://Panasonic/KX-MB1500|Обнаружено USB-устройство Panasonic (04da)\n'
    fi
    if [ "${CUPS_OK}" -eq 1 ]; then
        lpstat -p 2>/dev/null | while IFS= read -r ln; do
            [ -n "${ln}" ] || continue
            qn=$(printf '%s' "${ln}" | awk '{print $2}')
            qdesc=$(printf '%s' "${ln}" | tr '|' ' ')
            [ -n "${qn}" ] && printf 'QUEUE|%s|%s\n' "${qn}" "${qdesc}"
        done
    fi
    exit 0
fi

if [ "${CMD}" = "install-driver" ]; then
    ARC=$(find_driver_archive "${2:-auto}" 2>/dev/null || true)
    if [ -z "${ARC}" ]; then
        echo "ERR|Положите mccgdi-*.tar.gz в C:\\Zagruzki или на флешку и нажмите снова"
        exit 1
    fi
    OUT=$(install_driver_archive "${ARC}") || { echo "${OUT}"; exit 1; }
    do_auto_setup >/dev/null 2>&1 || true
    echo "${OUT}"
    exit 0
fi

if [ "${CMD}" = "auto-setup" ]; then
    do_auto_setup
    exit $?
fi

if [ "${CMD}" = "cancel-all" ]; then
    ensure_cups_running >/dev/null 2>&1 || true
    cancel -a >/dev/null 2>&1 || true
    echo "OK|Очередь печати полностью очищена"
    exit 0
fi

if [ "${CMD}" = "test-page" ]; then
    if ! ensure_cups_running; then
        echo "ERR|CUPS не запущен"
        exit 1
    fi
    DEF_PR=$(lpstat -d 2>/dev/null | awk -F': ' 'NF>=2{print $2; exit}' || true)
    if [ -z "${DEF_PR}" ]; then
        do_auto_setup >/dev/null 2>&1 || { echo "ERR|Принтер не настроен (подключите USB и нажмите Найти)"; exit 1; }
    fi
    TPDF=$(mktemp /tmp/kos27_testpage_XXXXXX.pdf)
    trap 'rm -f "${TPDF}" 2>/dev/null || true' EXIT
    if ! python3 /usr/local/bin/kos27-render-print.py test-page "${TPDF}" >/dev/null 2>&1; then
        echo "ERR|Не удалось сформировать пробную страницу"
        exit 1
    fi
    if lp -o media=A4 -- "${TPDF}" >/dev/null 2>&1; then
        echo "OK|Пробная страница отправлена на Panasonic KX-MB1500!"
        exit 0
    fi
    echo "ERR|Ошибка отправки задания в CUPS (проверьте принтер и бумагу)"
    exit 1
fi

if [ "${CMD}" = "print" ] && [ -n "${2:-}" ]; then
    FILE="$2"
    [ -f "${FILE}" ] || { echo "ERR|Файл для печати не найден"; exit 1; }
    if ! ensure_cups_running; then
        echo "ERR|Служба печати CUPS не запущена"
        exit 1
    fi
    DEF_PR=$(lpstat -d 2>/dev/null | awk -F': ' 'NF>=2{print $2; exit}' || true)
    if [ -z "${DEF_PR}" ]; then
        do_auto_setup >/dev/null 2>&1 || { echo "ERR|Принтер не настроен — откройте окно «Принтер»"; exit 1; }
    fi
    case "${FILE}" in
        *.pdf|*.PDF|*.ps|*.PS)
            if lp -o media=A4 -- "${FILE}" >/dev/null 2>&1; then
                echo "OK|Отправлено на печать: $(basename "${FILE}")"
                exit 0
            fi
            ;;
        *.png|*.PNG|*.jpg|*.JPG|*.jpeg|*.JPEG|*.bmp|*.BMP)
            if lp -o media=A4 -o fit-to-page -- "${FILE}" >/dev/null 2>&1; then
                echo "OK|Изображение отправлено на печать: $(basename "${FILE}")"
                exit 0
            fi
            ;;
        *)
            TPDF=$(mktemp /tmp/kos27_print_XXXXXX.pdf)
            trap 'rm -f "${TPDF}" 2>/dev/null || true' EXIT
            if python3 /usr/local/bin/kos27-render-print.py text "${FILE}" "${TPDF}" >/dev/null 2>&1 && \
               lp -o media=A4 -- "${TPDF}" >/dev/null 2>&1; then
                echo "OK|Документ отправлен на печать: $(basename "${FILE}")"
                exit 0
            fi
            ;;
    esac
    echo "ERR|Не удалось отправить документ на печать"
    exit 1
fi

if [ "${CMD}" = "scan" ]; then
    if ! command -v scanimage >/dev/null 2>&1; then
        echo "ERR|Утилита сканирования (sane-utils) не установлена"
        exit 1
    fi
    mkdir -p /var/lib/kos27/drive_c/Zagruzki
    OUT_PNG="/var/lib/kos27/drive_c/Zagruzki/Scan_$(date +%Y%m%d_%H%M%S)_$$.png"
    TMP_PNG=$(mktemp /tmp/kos27_scan_XXXXXX.png)
    trap 'rm -f "${TMP_PNG}" 2>/dev/null || true' EXIT
    if scanimage --format=png --resolution 200 > "${TMP_PNG}" 2>/dev/null && [ -s "${TMP_PNG}" ]; then
        mv -f "${TMP_PNG}" "${OUT_PNG}"
        echo "OK|Скан сохранён: C:\\Zagruzki\\$(basename "${OUT_PNG}")"
        exit 0
    fi
    echo "ERR|Сканер Panasonic KX-MB1500 не найден (проверьте USB и драйвер panamfs-scan)"
    exit 1
fi

echo "ERR|Неизвестная команда принтера: ${CMD}"
exit 1
