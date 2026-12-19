#!/bin/sh
# KOS27 v20.5 X11 Desktop Session — Live KOS27 Desktop + Floating Windowed Chromium, 3D OpenGL, Steam, Wine, Java!
export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
export HOME=/var/lib/kos27
export LANG=ru_RU.UTF-8
export XDG_RUNTIME_DIR=/tmp/runtime-kos27
export PULSE_RUNTIME_PATH=/tmp/runtime-kos27/pulse
export LIBVA_DRIVER_NAME=i965
export MESA_GLTHREAD=true
unset PULSE_SERVER 2>/dev/null || true

mkdir -p "${XDG_RUNTIME_DIR}" /var/lib/kos27/.config/openbox /var/lib/kos27/.themes/KOS27/openbox-3

# Classic KOS27 / Windows 98 Navy Blue Openbox theme so Chromium & 3D windows match KOS27!
cat > /var/lib/kos27/.themes/KOS27/openbox-3/themerc << 'EOF'
border.width: 2
window.client.padding.width: 0
window.client.padding.height: 0
padding.width: 4
padding.height: 3
window.active.border.color: #0A246A
window.inactive.border.color: #808080
window.active.title.bg: flat gradient horizontal
window.active.title.bg.color: #0A246A
window.active.title.bg.colorTo: #2B7CD8
window.active.label.text.color: #FFFFFF
window.inactive.title.bg: flat gradient horizontal
window.inactive.title.bg.color: #808080
window.inactive.title.bg.colorTo: #B0B0B0
window.inactive.label.text.color: #E0E0E0
window.active.button.unpressed.bg: flat solid
window.active.button.unpressed.bg.color: #D4D0C8
window.active.button.unpressed.image.color: #101010
window.active.button.hover.bg: flat solid
window.active.button.hover.bg.color: #F4F2EE
window.active.button.hover.image.color: #0A246A
window.inactive.button.unpressed.bg: flat solid
window.inactive.button.unpressed.bg.color: #D4D0C8
window.inactive.button.unpressed.image.color: #606060
EOF

# Openbox config: reserve bottom 32px for KOS27 Taskbar & allow full drag/resize/minimize/maximize!
cat > /var/lib/kos27/.config/openbox/rc.xml << 'EOF'
<?xml version="1.0" encoding="UTF-8"?>
<openbox_config xmlns="http://openbox.org/3.4/rc">
  <resistance><strength>10</strength><screen_edge_strength>15</screen_edge_strength></resistance>
  <focus>
    <focusNew>yes</focusNew>
    <followMouse>no</followMouse>
    <focusLast>yes</focusLast>
    <raiseOnFocus>yes</raiseOnFocus>
  </focus>
  <placement><policy>Smart</policy><center>yes</center></placement>
  <theme>
    <name>KOS27</name>
    <titleLayout>NLIMC</titleLayout>
    <keepBorder>yes</keepBorder>
    <animateIconify>no</animateIconify>
  </theme>
  <desktops><number>1</number><firstdesk>1</firstdesk><popupTime>0</popupTime></desktops>
  <resize><drawContents>no</drawContents><popupShow>Nonpixel</popupShow></resize>
  <margins><top>0</top><bottom>32</bottom><left>0</left><right>0</right></margins>
  <keyboard>
    <keybind key="A-F4">
      <action name="If">
        <query target="default"><title>KOS27 Desktop</title></query>
        <then><action name="Execute"><command>sh -c 'printf close &gt; /tmp/kos27_wm_cmd.$$ &amp;&amp; mv -f /tmp/kos27_wm_cmd.$$ /tmp/kos27_wm_cmd &amp;&amp; pkill -USR1 -x kos27-shell'</command></action></then>
        <else><action name="Close"/></else>
      </action>
    </keybind>
    <keybind key="A-Tab">
      <action name="If">
        <query target="default"><title>KOS27 Desktop</title></query>
        <then><action name="Execute"><command>sh -c 'printf alt-tab &gt; /tmp/kos27_wm_cmd.$$ &amp;&amp; mv -f /tmp/kos27_wm_cmd.$$ /tmp/kos27_wm_cmd &amp;&amp; pkill -USR1 -x kos27-shell'</command></action></then>
        <else><action name="NextWindow"/></else>
      </action>
    </keybind>
    <keybind key="Print"><action name="Execute"><command>sh -c 'printf screenshot &gt; /tmp/kos27_wm_cmd.$$ &amp;&amp; mv -f /tmp/kos27_wm_cmd.$$ /tmp/kos27_wm_cmd &amp;&amp; pkill -USR1 -x kos27-shell'</command></action></keybind>
    <keybind key="XF86AudioRaiseVolume"><action name="Execute"><command>sh -c 'printf vol-up &gt; /tmp/kos27_wm_cmd.$$ &amp;&amp; mv -f /tmp/kos27_wm_cmd.$$ /tmp/kos27_wm_cmd &amp;&amp; pkill -USR1 -x kos27-shell'</command></action></keybind>
    <keybind key="XF86AudioLowerVolume"><action name="Execute"><command>sh -c 'printf vol-down &gt; /tmp/kos27_wm_cmd.$$ &amp;&amp; mv -f /tmp/kos27_wm_cmd.$$ /tmp/kos27_wm_cmd &amp;&amp; pkill -USR1 -x kos27-shell'</command></action></keybind>
    <keybind key="XF86AudioMute"><action name="Execute"><command>sh -c 'printf vol-mute &gt; /tmp/kos27_wm_cmd.$$ &amp;&amp; mv -f /tmp/kos27_wm_cmd.$$ /tmp/kos27_wm_cmd &amp;&amp; pkill -USR1 -x kos27-shell'</command></action></keybind>
    <keybind key="XF86MonBrightnessUp"><action name="Execute"><command>sh -c 'printf brt-up &gt; /tmp/kos27_wm_cmd.$$ &amp;&amp; mv -f /tmp/kos27_wm_cmd.$$ /tmp/kos27_wm_cmd &amp;&amp; pkill -USR1 -x kos27-shell'</command></action></keybind>
    <keybind key="XF86MonBrightnessDown"><action name="Execute"><command>sh -c 'printf brt-down &gt; /tmp/kos27_wm_cmd.$$ &amp;&amp; mv -f /tmp/kos27_wm_cmd.$$ /tmp/kos27_wm_cmd &amp;&amp; pkill -USR1 -x kos27-shell'</command></action></keybind>
    <keybind key="C-Escape"><action name="Execute"><command>sh -c 'printf start &gt; /tmp/kos27_wm_cmd.$$ &amp;&amp; mv -f /tmp/kos27_wm_cmd.$$ /tmp/kos27_wm_cmd &amp;&amp; pkill -USR1 -x kos27-shell'</command></action></keybind>
    <keybind key="W-space"><action name="Execute"><command>sh -c 'printf start &gt; /tmp/kos27_wm_cmd.$$ &amp;&amp; mv -f /tmp/kos27_wm_cmd.$$ /tmp/kos27_wm_cmd &amp;&amp; pkill -USR1 -x kos27-shell'</command></action></keybind>
    <keybind key="W-d"><action name="Execute"><command>pkill -USR2 -x kos27-shell</command></action></keybind>
    <keybind key="W-e"><action name="Execute"><command>sh -c 'printf explorer &gt; /tmp/kos27_wm_cmd.$$ &amp;&amp; mv -f /tmp/kos27_wm_cmd.$$ /tmp/kos27_wm_cmd &amp;&amp; pkill -USR1 -x kos27-shell'</command></action></keybind>
    <keybind key="W-r"><action name="Execute"><command>sh -c 'printf cmd &gt; /tmp/kos27_wm_cmd.$$ &amp;&amp; mv -f /tmp/kos27_wm_cmd.$$ /tmp/kos27_wm_cmd &amp;&amp; pkill -USR1 -x kos27-shell'</command></action></keybind>
    <keybind key="W-l"><action name="Execute"><command>sh -c 'printf sleep &gt; /tmp/kos27_wm_cmd.$$ &amp;&amp; mv -f /tmp/kos27_wm_cmd.$$ /tmp/kos27_wm_cmd &amp;&amp; pkill -USR1 -x kos27-shell'</command></action></keybind>
    <keybind key="C-S-Escape"><action name="Execute"><command>sh -c 'printf taskmgr &gt; /tmp/kos27_wm_cmd.$$ &amp;&amp; mv -f /tmp/kos27_wm_cmd.$$ /tmp/kos27_wm_cmd &amp;&amp; pkill -USR1 -x kos27-shell'</command></action></keybind>
    <keybind key="W-Left">
      <action name="If">
        <query target="default"><title>KOS27 Desktop</title></query>
        <then><action name="Execute"><command>sh -c 'printf snap-left &gt; /tmp/kos27_wm_cmd.$$ &amp;&amp; mv -f /tmp/kos27_wm_cmd.$$ /tmp/kos27_wm_cmd &amp;&amp; pkill -USR1 -x kos27-shell'</command></action></then>
        <else><action name="UnmaximizeFull"/><action name="MoveResizeTo"><x>0</x><y>0</y><width>50%</width><height>100%</height></action></else>
      </action>
    </keybind>
    <keybind key="W-Right">
      <action name="If">
        <query target="default"><title>KOS27 Desktop</title></query>
        <then><action name="Execute"><command>sh -c 'printf snap-right &gt; /tmp/kos27_wm_cmd.$$ &amp;&amp; mv -f /tmp/kos27_wm_cmd.$$ /tmp/kos27_wm_cmd &amp;&amp; pkill -USR1 -x kos27-shell'</command></action></then>
        <else><action name="UnmaximizeFull"/><action name="MoveResizeTo"><x>-0</x><y>0</y><width>50%</width><height>100%</height></action></else>
      </action>
    </keybind>
    <keybind key="W-Up">
      <action name="If">
        <query target="default"><title>KOS27 Desktop</title></query>
        <then><action name="Execute"><command>sh -c 'printf snap-up &gt; /tmp/kos27_wm_cmd.$$ &amp;&amp; mv -f /tmp/kos27_wm_cmd.$$ /tmp/kos27_wm_cmd &amp;&amp; pkill -USR1 -x kos27-shell'</command></action></then>
        <else><action name="MaximizeFull"/></else>
      </action>
    </keybind>
    <keybind key="W-Down">
      <action name="If">
        <query target="default"><title>KOS27 Desktop</title></query>
        <then><action name="Execute"><command>sh -c 'printf snap-down &gt; /tmp/kos27_wm_cmd.$$ &amp;&amp; mv -f /tmp/kos27_wm_cmd.$$ /tmp/kos27_wm_cmd &amp;&amp; pkill -USR1 -x kos27-shell'</command></action></then>
        <else><action name="Iconify"/></else>
      </action>
    </keybind>
  </keyboard>
  <mouse>
    <context name="Frame">
      <mousebind button="Left" action="Press"><action name="Focus"/><action name="Raise"/></mousebind>
      <mousebind button="Right" action="Press"><action name="Focus"/><action name="Raise"/></mousebind>
    </context>
    <context name="Titlebar">
      <mousebind button="Left" action="Press"><action name="Focus"/><action name="Raise"/></mousebind>
      <mousebind button="Left" action="Drag"><action name="Move"/></mousebind>
      <mousebind button="Left" action="DoubleClick"><action name="ToggleMaximize"/></mousebind>
    </context>
    <context name="Top"><mousebind button="Left" action="Drag"><action name="Resize"><edge>top</edge></action></mousebind></context>
    <context name="Left"><mousebind button="Left" action="Drag"><action name="Resize"><edge>left</edge></action></mousebind></context>
    <context name="Right"><mousebind button="Left" action="Drag"><action name="Resize"><edge>right</edge></action></mousebind></context>
    <context name="Bottom"><mousebind button="Left" action="Drag"><action name="Resize"><edge>bottom</edge></action></mousebind></context>
    <context name="TLCorner"><mousebind button="Left" action="Drag"><action name="Resize"/></mousebind></context>
    <context name="TRCorner"><mousebind button="Left" action="Drag"><action name="Resize"/></mousebind></context>
    <context name="BRCorner"><mousebind button="Left" action="Drag"><action name="Resize"/></mousebind></context>
    <context name="BLCorner"><mousebind button="Left" action="Drag"><action name="Resize"/></mousebind></context>
    <context name="Client">
      <mousebind button="Left" action="Press"><action name="Focus"/><action name="Raise"/></mousebind>
      <mousebind button="Right" action="Press"><action name="Focus"/><action name="Raise"/></mousebind>
    </context>
    <context name="Iconify"><mousebind button="Left" action="Click"><action name="Iconify"/></mousebind></context>
    <context name="Maximize"><mousebind button="Left" action="Click"><action name="ToggleMaximize"/></mousebind></context>
    <context name="Close"><mousebind button="Left" action="Click"><action name="Close"/></mousebind></context>
  </mouse>
</openbox_config>
EOF

[ -r /var/lib/kos27/display.conf ] && /usr/local/bin/kos27-display.sh apply-xrandr >/dev/null 2>&1 || true
setxkbmap -layout us,ru -option grp:alt_shift_toggle 2>/dev/null || true
xset s off -dpms 2>/dev/null || true
xsetroot -cursor_name left_ptr -solid "#000000" 2>/dev/null || true

openbox --config-file /var/lib/kos27/.config/openbox/rc.xml >/dev/null 2>&1 &
WM_PID=$!
w=0
while [ "$w" -lt 35 ]; do
    xprop -root _NET_SUPPORTING_WM_CHECK >/dev/null 2>&1 && break
    sleep 0.04
    w=$((w + 1))
done

touch /tmp/kos27_x11_started 2>/dev/null || true

SH_CRASH=0
while true; do
    T0=$(date +%s 2>/dev/null || echo 0)
    SP_ARG=""
    if [ -f /tmp/kos27_splash_shown ]; then SP_ARG="--no-splash"; rm -f /tmp/kos27_splash_shown; fi
    /usr/local/bin/kos27-shell --x11 ${SP_ARG}
    RC=$?
    if [ "${RC}" -eq 42 ] || [ -f /tmp/kos27_power_exit ]; then
        break
    fi
    T1=$(date +%s 2>/dev/null || echo 0)
    if [ "$((T1 - T0))" -lt 4 ]; then
        SH_CRASH=$((SH_CRASH + 1))
        [ "${SH_CRASH}" -ge 3 ] && { rm -f /tmp/kos27_x11_started; break; }
    else
        SH_CRASH=0
    fi
    sleep 0.4
done

kill "${WM_PID}" 2>/dev/null || true
