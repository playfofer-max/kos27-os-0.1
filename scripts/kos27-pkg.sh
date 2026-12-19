#!/bin/sh
# KOS27 v20.5 Software Store, .deb Package Installer & System Security Updater
# Usage:
#   kos27-pkg.sh list
#   kos27-pkg.sh install <pkg_name>
#   kos27-pkg.sh remove <pkg_name>
#   kos27-pkg.sh install-deb <file.deb>
#   kos27-pkg.sh find-deb
#   kos27-pkg.sh update-os
export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
export DEBIAN_FRONTEND=noninteractive
export HOME=/var/lib/kos27
export LANG=ru_RU.UTF-8

CMD="${1:-list}"

# Curated safe Debian Bookworm desktop catalog: pkg|title|exec_bin|desc
CATALOG='
telegram-desktop|Telegram Desktop|telegram-desktop|Мессенджер Telegram (официальный)
vlc|VLC Media Player|vlc|Всеядный видеоплеер и IPTV
gimp|GIMP (Графика)|gimp|Редактор фото и изображений
libreoffice-writer|LibreOffice Writer|lowriter|Полноценный редактор Word (.docx)
audacity|Audacity (Аудио)|audacity|Запись и монтаж аудиодорожек
geany|Geany (Код)|geany|Лёгкая среда разработки (C/Python)
qbittorrent|qBittorrent|qbittorrent|Удобный торрент-клиент
pcmanfm|PCManFM (Файлы)|pcmanfm|Быстрый файловый менеджер с вкладками
'

is_pkg_installed() {
    dpkg-query -W -f='${Status}' "$1" 2>/dev/null | grep -q "install ok installed"
}

validate_pkg_name() {
    printf '%s' "$1" | grep -Eq '^[a-z0-9][a-z0-9+.-]{1,62}$'
}

if [ "${CMD}" = "list" ]; then
    printf '%s\n' "${CATALOG}" | while IFS='|' read -r pkg title bin desc; do
        [ -n "${pkg}" ] || continue
        st=0
        is_pkg_installed "${pkg}" && st=1
        printf 'PKG|%s|%s|%s|%d|%s\n' "${pkg}" "${title}" "${bin}" "${st}" "${desc}"
    done
    exit 0
fi

if [ "${CMD}" = "find-deb" ]; then
    for dir in /var/lib/kos27/drive_c/Zagruzki /var/lib/kos27/drive_c/Rabochiy_stol /var/lib/kos27/drive_c /media/kos27/D /media/kos27/E; do
        [ -d "${dir}" ] || continue
        for f in "${dir}"/*.deb; do
            if [ -f "${f}" ]; then
                echo "${f}"
                exit 0
            fi
        done
    done
    exit 1
fi

if [ "${CMD}" = "install" ] && [ -n "${2:-}" ]; then
    PKG="$2"
    validate_pkg_name "${PKG}" || { echo "ERR|Некорректное имя пакета: ${PKG}"; exit 1; }
    echo "PROG|Обновление списка пакетов Debian..."
    if ! apt-get update -qq >/var/log/kos27-pkg.log 2>&1; then
        echo "ERR|Нет интернета или репозитории Debian недоступны"
        exit 1
    fi
    echo "PROG|Установка ${PKG} (подождите 1-3 мин.)..."
    if apt-get install -y -qq --no-install-recommends "${PKG}" >>/var/log/kos27-pkg.log 2>&1; then
        rm -rf /var/lib/apt/lists/* 2>/dev/null || true
        echo "OK|Установлено: ${PKG}!"
        exit 0
    fi
    echo "ERR|Ошибка установки ${PKG} (см. /var/log/kos27-pkg.log)"
    exit 1
fi

if [ "${CMD}" = "remove" ] && [ -n "${2:-}" ]; then
    PKG="$2"
    validate_pkg_name "${PKG}" || { echo "ERR|Некорректное имя пакета: ${PKG}"; exit 1; }
    echo "PROG|Удаление ${PKG}..."
    if apt-get purge -y -qq "${PKG}" >/var/log/kos27-pkg.log 2>&1; then
        apt-get autoremove -y -qq >>/var/log/kos27-pkg.log 2>&1 || true
        echo "OK|Удалено: ${PKG}."
        exit 0
    fi
    echo "ERR|Не удалось удалить ${PKG}"
    exit 1
fi

if [ "${CMD}" = "install-deb" ] && [ -n "${2:-}" ]; then
    DEB="$2"
    [ -f "${DEB}" ] || { echo "ERR|Файл .deb не найден: ${DEB}"; exit 1; }
    DEB_ABS=$(readlink -f "${DEB}" 2>/dev/null || echo "${DEB}")
    case "${DEB_ABS}" in /*) ;; *) DEB_ABS="./${DEB_ABS}" ;; esac
    if ! dpkg-deb --info "${DEB_ABS}" >/dev/null 2>&1; then
        echo "ERR|Повреждённый или некорректный .deb пакет"
        exit 1
    fi
    PNAME=$(dpkg-deb -f "${DEB_ABS}" Package 2>/dev/null | tr -d '\r\n|' || basename "${DEB_ABS}")
    echo "PROG|Обновление зависимостей для ${PNAME}..."
    apt-get update -qq >/var/log/kos27-pkg.log 2>&1 || true
    echo "PROG|Установка ${PNAME} из $(basename "${DEB_ABS}")..."
    if apt-get install -y -qq --no-install-recommends "${DEB_ABS}" >>/var/log/kos27-pkg.log 2>&1; then
        rm -rf /var/lib/apt/lists/* 2>/dev/null || true
        echo "OK|Пакет ${PNAME} успешно установлен!"
        exit 0
    fi
    dpkg -i "${DEB_ABS}" >>/var/log/kos27-pkg.log 2>&1 || true
    if apt-get install -f -y -qq --no-install-recommends >>/var/log/kos27-pkg.log 2>&1 && is_pkg_installed "${PNAME}"; then
        rm -rf /var/lib/apt/lists/* 2>/dev/null || true
        echo "OK|Пакет ${PNAME} установлен с зависимостями!"
        exit 0
    fi
    echo "ERR|Ошибка установки ${PNAME} (см. /var/log/kos27-pkg.log)"
    exit 1
fi

if [ "${CMD}" = "update-os" ]; then
    echo "PROG|Проверка обновлений безопасности Debian 12..."
    if ! apt-get update -qq >/var/log/kos27-pkg.log 2>&1; then
        echo "ERR|Нет подключения к интернету для обновления ОС"
        exit 1
    fi
    echo "PROG|Установка обновлений безопасности системы..."
    if apt-get upgrade -y -qq --no-install-recommends >>/var/log/kos27-pkg.log 2>&1; then
        rm -rf /var/lib/apt/lists/* 2>/dev/null || true
        echo "OK|Система обновлена (Debian Bookworm Security OK)!"
        exit 0
    fi
    echo "ERR|Ошибка обновления пакетов (см. /var/log/kos27-pkg.log)"
    exit 1
fi

echo "ERR|Неизвестная команда: ${CMD}"
exit 1
