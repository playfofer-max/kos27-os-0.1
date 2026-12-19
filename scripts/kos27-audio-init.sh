#!/bin/sh
# KOS27 v20.5 Bulletproof Audio Init for HP ProBook 420 G2 (Guarantees Sound During Setup & Desktop!)
export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
export HOME=/var/lib/kos27
export XDG_RUNTIME_DIR=/tmp/runtime-kos27
export PULSE_RUNTIME_PATH=/tmp/runtime-kos27/pulse
mkdir -p "${XDG_RUNTIME_DIR}" /var/log
chmod 700 "${XDG_RUNTIME_DIR}"
rm -f /tmp/kos27_audio_ready 2>/dev/null || true

# 1. Ensure Intel HDA & Realtek codec kernel modules are loaded immediately
modprobe snd_hda_intel 2>/dev/null || true
modprobe snd_hda_codec_realtek 2>/dev/null || true
modprobe snd_hda_codec_hdmi 2>/dev/null || true

pick_analog_card() {
    [ -r /proc/asound/cards ] || return
    awk '/^[[:space:]]*[0-9]+ \[/{
        line=$0
        gsub(/^[[:space:]]+/, "", line)
        split(line, a, " ")
        idx=a[1]
        if (tolower(line) !~ /hdmi|loopback|dummy|pcsp/) { print idx; exit }
    }' /proc/asound/cards 2>/dev/null || true
}

# 2. Wait up to 6 seconds specifically for the REAL analog PCH card (HDMI card 0 often registers first!)
CARD=""
i=0
while [ "$i" -lt 60 ]; do
    CARD=$(pick_analog_card)
    [ -n "${CARD}" ] && break
    sleep 0.1
    i=$((i + 1))
done
if [ -z "${CARD}" ]; then
    # Fallback to first available card if system has no analog PCH
    CARD=$(awk '/^[[:space:]]*[0-9]+ \[/{ gsub(/^[[:space:]]+/, "", $0); split($0, a, " "); print a[1]; exit }' /proc/asound/cards 2>/dev/null || echo "0")
fi
[ -n "${CARD}" ] || CARD="0"
echo "${CARD}" > /tmp/kos27_audio_card

# 3. Unmute ALL analog outputs & microphone on the real sound card!
for ctl in Master Speaker "Bass Speaker" Headphone PCM Front Surround Center LFE Line "Line Out"; do
    amixer -c "${CARD}" -q sset "${ctl}" unmute 100% 2>/dev/null || true
done
amixer -c "${CARD}" -q sset Master unmute 85% 2>/dev/null || true
amixer -c "${CARD}" -q sset Capture cap 85% 2>/dev/null || true
amixer -c "${CARD}" -q sset "Internal Mic Boost" 50% 2>/dev/null || true
amixer -c "${CARD}" -q sset "Mic Boost" 50% 2>/dev/null || true

# 4. Write direct ALSA dmix config pointing to the REAL analog card (hardware native rate — no 48kHz lock!)
cat > /etc/asound.conf << EOF
pcm.kos27_dmix {
    type dmix
    ipc_key 102427
    ipc_perm 0666
    slave {
        pcm "hw:${CARD},0"
        period_time 0
        period_size 2048
        buffer_size 16384
    }
}
pcm.kos27_dsnoop {
    type dsnoop
    ipc_key 102428
    ipc_perm 0666
    slave {
        pcm "hw:${CARD},0"
    }
}
pcm.kos27_duplex {
    type asym
    playback.pcm "kos27_dmix"
    capture.pcm "kos27_dsnoop"
}
pcm.!default {
    type plug
    slave.pcm "kos27_duplex"
}
ctl.!default {
    type hw
    card ${CARD}
}
EOF

# 5. Start PulseAudio cleanly & VERIFY it has a REAL hardware sink (NEVER trap audio in auto_null Dummy Output!)
pulseaudio --kill >/dev/null 2>&1 || true
sleep 0.2
pulseaudio --start --exit-idle-time=-1 --disallow-exit --log-target=file:/var/log/kos27-pa.log 2>/dev/null || true

PA_OK=0
REAL_SINK=""
k=0
while [ "$k" -lt 20 ]; do
    if pactl info >/dev/null 2>&1; then
        REAL_SINK=$(pactl list short sinks 2>/dev/null | awk 'tolower($2) ~ /analog/ {print $2; exit}')
        [ -n "${REAL_SINK}" ] && break
        # If any non-dummy sink exists, wait a bit more for analog, or check on iteration >= 8
        if [ "$k" -ge 8 ]; then
            ANY_HW=$(pactl list short sinks 2>/dev/null | awk '$2 != "auto_null" {print $2; exit}')
            if [ -n "${ANY_HW}" ]; then
                REAL_SINK="${ANY_HW}"
                break
            fi
        fi
    fi
    sleep 0.1
    k=$((k + 1))
done

# If PulseAudio started but ONLY has auto_null (common on early boot before udev settles!), attach real PCH card directly!
if pactl info >/dev/null 2>&1 && [ -z "${REAL_SINK}" ]; then
    pactl load-module module-alsa-sink device="plughw:${CARD},0" sink_name="kos27_analog" >/dev/null 2>&1 || true
    pactl load-module module-alsa-source device="plughw:${CARD},0" source_name="kos27_mic" >/dev/null 2>&1 || true
    sleep 0.3
    REAL_SINK=$(pactl list short sinks 2>/dev/null | awk '$2 != "auto_null" {print $2; exit}')
fi

if [ -n "${REAL_SINK}" ]; then
    PA_OK=1
    pactl set-default-sink "${REAL_SINK}" 2>/dev/null || true
    pactl set-sink-mute "${REAL_SINK}" 0 2>/dev/null || true
    pactl set-sink-volume "${REAL_SINK}" 85% 2>/dev/null || true
    # Allow non-root apps (Steam kosuser, 32-bit Wine, Java/TLauncher) to connect cleanly
    pactl load-module module-native-protocol-tcp auth-ip-acl=127.0.0.1 auth-anonymous=1 >/dev/null 2>&1 || true

    if [ -f /usr/lib/x86_64-linux-gnu/alsa-lib/libasound_module_pcm_pulse.so ]; then
        cat > /etc/asound.conf << 'EOF'
pcm.!default {
    type pulse
    fallback "sysdefault"
}
ctl.!default {
    type pulse
    fallback "sysdefault"
}
EOF
    fi
    echo "pulse" > /tmp/kos27_audio_backend
else
    # PulseAudio failed or only had Dummy Output -> STOP PulseAudio so direct ALSA dmix owns hw:CARD,0 cleanly!
    pulseaudio --kill >/dev/null 2>&1 || true
    echo "alsa" > /tmp/kos27_audio_backend
fi

echo "KOS27 Audio Ready: card=${CARD} backend=$(cat /tmp/kos27_audio_backend) sink=${REAL_SINK:-alsa_dmix} pa_ok=${PA_OK}"
chmod 644 /etc/asound.conf /tmp/kos27_audio_card /tmp/kos27_audio_backend 2>/dev/null || true
touch /tmp/kos27_audio_ready 2>/dev/null || true
