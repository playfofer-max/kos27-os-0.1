echo "=== [6/6] Установка тихого загрузчика GRUB (Legacy + UEFI) ==="
VMLINUZ=$(basename "$(ls "${MNT}"/boot/vmlinuz-* | head -n 1)")
INITRD=$(basename "$(ls "${MNT}"/boot/initrd.img-* | head -n 1)")

mkdir -p "${MNT}/boot/grub"
cat > "${MNT}/boot/grub/grub.cfg" << EOF
set timeout=0
set default=0
insmod all_video
insmod gfxterm
set gfxmode=auto
set gfxpayload=keep
menuentry "KOS27" {
    search --no-floppy --fs-uuid --set=root ${ROOT_UUID}
    linux /boot/${VMLINUZ} root=UUID=${ROOT_UUID} ro quiet loglevel=0 rd.udev.log_level=0 udev.log_priority=0 logo.nologo vt.global_cursor_default=0 consoleblank=0 systemd.show_status=false fbcon=nodefer
    initrd /boot/${INITRD}
}
EOF

grub-install --target=i386-pc --boot-directory="${MNT}/boot" --recheck --force "${LOOP}"
grub-install --target=x86_64-efi --boot-directory="${MNT}/boot" --efi-directory="${MNT}/boot/efi" --bootloader-id=KOS27 --removable --no-nvram

sync
echo "ГОТОВО! Образ ${IMG_NAME} успешно собран!"
