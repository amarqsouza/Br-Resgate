#!/bin/busybox sh
# Dentro da VM do live.sh: monta o sistema da live, roda o deploy.sh nele e inicia o systemd.
/bin/busybox --install -s /bin 2>/dev/null; export PATH=/bin:/usr/bin:/usr/sbin
say() { printf '@@%s\n##%ss %s\n' "$*" "$(cut -d' ' -f1 /proc/uptime)" "$1" >/dev/ttyS0; }
mount -t proc proc /proc; mount -t sysfs sys /sys; mount -t devtmpfs dev /dev
for m in /modules/*.ko; do insmod "$m" 2>/dev/null; done
mkdir -p /lower/usr /lower/etc /lower/dpkg /rw /new
for t in usr etc dpkg; do mount -t 9p -o trans=virtio,version=9p2000.L,ro,cache=loose,msize=512000 $t /lower/$t || say "mount|$t"; done
mount -t tmpfs -o size=80%,mode=755 rw /rw
mount -t tmpfs -o size=20%,mode=755 new /new
mkdir -p /rw/usr /rw/usrw /rw/etc /rw/etcw /rw/dpkg /rw/dpkgw
cd /new; mkdir -p usr etc proc sys dev run tmp root home opt mnt media srv var/lib/dpkg var/log var/tmp var/cache var/lib/polkit-1 target probe
chmod 1777 tmp var/tmp; chmod 700 root
for d in bin sbin lib lib64; do ln -s usr/$d $d; done; ln -s /run var/run
mount -t overlay -o lowerdir=/lower/usr,upperdir=/rw/usr,workdir=/rw/usrw o /new/usr
mount -t overlay -o lowerdir=/lower/etc,upperdir=/rw/etc,workdir=/rw/etcw o /new/etc
mount -t overlay -o lowerdir=/lower/dpkg,upperdir=/rw/dpkg,workdir=/rw/dpkgw o /new/var/lib/dpkg
mount -t tmpfs -o mode=755 run /new/run; mkdir -p /new/run/live/medium

# A live começa sem o programa, mesmo que ele esteja instalado neste computador.
rm -rf /new/etc/xdg/autostart/com.br_os.resgate* /new/usr/local/share/applications/com.br_os.resgate* /new/usr/share/polkit-1/actions/com.br_os.resgate*
# O que é deste computador, e não de uma live: contas, discos, serviços e tela de entrada.
cd /new/etc
awk -F: '$3 < 1000 || $3 == 65534' /lower/etc/passwd >passwd; echo 'bros:x:1000:1000:Live:/home/bros:/bin/bash' >>passwd
awk -F: '$3 < 1000 || $3 == 65534' OFS=: /lower/etc/group | awk -F: -v OFS=: '{ $4 = ($1 ~ /^(sudo|audio|video|plugdev|netdev|render|input)$/) ? "bros" : ""; print }' >group; echo 'bros:x:1000:' >>group
rm -f shadow gshadow sudoers; rm -rf sudoers.d sddm.conf.d sddm.conf polkit-1/rules.d
# "!": a senha não funciona, então só a regra da live pode autorizar.
awk -F: '{ print $1 ":!:19000:0:99999:7:::" }' passwd >shadow; chmod 640 shadow
printf 'Defaults env_reset\nDefaults secure_path="/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin"\nroot ALL=(ALL) ALL\nbros ALL=(ALL) NOPASSWD: ALL\n' >sudoers; chmod 440 sudoers
mkdir -p polkit-1/rules.d sddm.conf.d
printf '[Autologin]\nUser=bros\nSession=plasma\n[General]\nDisplayServer=wayland\n' >sddm.conf
: >fstab; echo bros >hostname; echo 0123456789abcdef0123456789abcdef >machine-id
rm -f locale.conf default/locale; printf 'LANG=en_US.UTF-8\n' >locale.conf; ln -s ../locale.conf default/locale
for f in discoverrc plasmashellrc kwinrc kdeglobals plasma-org.kde.plasma.desktop-appletsrc; do rm -f xdg/$f; done
printf '[Daemon]\nAutolock=false\nLockOnResume=false\n' >xdg/kscreenlockerrc
for u in NetworkManager NetworkManager-wait-online NetworkManager-dispatcher networking ModemManager wpa_supplicant bluetooth tor windscribe-helper \
    nvidia-hibernate nvidia-persistenced nvidia-resume nvidia-suspend lm-sensors sysstat smartmontools systemd-timesyncd avahi-daemon fwupd cron grub-common \
    apparmor ldconfig e2scrub_reap icecast2 cups; do ln -sf /dev/null systemd/system/$u.service; done
# Os módulos da placa de vídeo deste computador não servem na VM.
rm -f modules-load.d/*; ln -sf /dev/null systemd/system/systemd-modules-load.service; ln -sf /dev/null systemd/system/avahi-daemon.socket
for u in apt-daily apt-daily-upgrade dpkg-db-backup e2scrub_all fstrim fwupd-refresh logrotate man-db; do ln -sf /dev/null systemd/system/$u.timer; done

# A mesma regra do live-config (componente 1080-policykit), para o usuário da live.
cat >/new/usr/share/polkit-1/rules.d/sudo_on_live.rules <<'T'
polkit.addRule(function(action, subject) {
    if (subject.local && subject.active && subject.user === "bros" && subject.isInGroup("sudo")) {
        return polkit.Result.YES;
    }
});
T

# Um settings.conf do Calamares, como o que o BrOS Builder põe na ISO.
mkdir -p calamares/modules
cat >calamares/settings.conf <<'T'
---
modules-search: [ local, /probe/modules ]
instances:
  - id: repos
    module: shellprocess
    config: shellprocess_repos.conf
sequence:
- exec:
  - setroot
  - umount
branding: default
prompt-install: false
dont-chroot: false
oem-setup: false
disable-cancel: false
disable-cancel-during-exec: false
quit-at-end: true
T
cp -r /probe/. /new/probe/
mkdir -p /new/probe/modules/setroot
printf -- '---\ntype: "job"\nname: "setroot"\ninterface: "python"\nscript: "main.py"\n' >/new/probe/modules/setroot/module.desc
printf 'import libcalamares\n\ndef run():\n    libcalamares.globalstorage.insert("rootMountPoint", "/target")\n    return None\n' >/new/probe/modules/setroot/main.py

for d in proc sys dev; do mount -o bind /$d /new/$d; done
mkdir -p /new/dev/pts /new/dev/shm; mount -t devpts devpts /new/dev/pts
say disk-start
# Um sistema instalado no disco, para a busca achar.
chroot /new /bin/sh -c 'PATH=/usr/sbin:/usr/bin; printf "label: gpt\nsize=80MiB, type=L\nsize=150MiB, type=L\n" | sfdisk -q /dev/vda; udevadm settle; mkfs.ext4 -q /dev/vda1 && mount /dev/vda1 /mnt && mkdir -p /mnt/etc /mnt/usr /mnt/var/lib/dpkg /mnt/home/ana && printf "NAME=\"Br OS\"\nID=bros\nVERSION_ID=\"13\"\nPRETTY_NAME=\"Br OS 13\"\n" >/mnt/etc/os-release && echo "ana:x:1000:1000::/home/ana:/bin/bash" >/mnt/etc/passwd && touch /mnt/var/lib/dpkg/status && cp -r /mnt /tmp/copy && umount /mnt
export DM_DISABLE_UDEV=1; modprobe dm_crypt; printf senha | cryptsetup luksFormat -q --type luks1 --pbkdf-force-iterations 1000 --uuid 44444444-4444-4444-8444-444444444444 /dev/vda2 - && printf senha | cryptsetup open --key-file - /dev/vda2 x && mkfs.ext4 -q /dev/mapper/x && mount /dev/mapper/x /mnt && cp -r /tmp/copy/. /mnt/ && sed -i s/ana/rui/g /mnt/etc/passwd && echo "/dev/mapper/luks-44444444-4444-4444-8444-444444444444 / ext4 defaults 0 1" >/mnt/etc/fstab && umount /mnt && cryptsetup close x && rm -rf /tmp/copy' >/tmp/disk 2>&1 && say "disks|ok" || say "disks|$(tr '\n' ' ' </tmp/disk)"

# Como no chroot do live-build: copiar o dist/, rodar o deploy.sh e apagar a cópia.
cp -r /new/probe/dist /new/tmp/br-resgate
chroot /new /usr/bin/env -i PATH=/usr/sbin:/usr/bin:/sbin:/bin HOME=/root LC_ALL=C /tmp/br-resgate/deploy.sh </dev/null >/tmp/deploy 2>&1
result=$?; say "deploy|$result"; sed 's/^/##deploy: /' /tmp/deploy >/dev/ttyS0
[ $result = 0 ] || { sync; poweroff -f; }
rm -rf /new/tmp/br-resgate
grep -q 'shellprocess@resgate' calamares/settings.conf && say "calamares-step|yes"
# Só o passo da remoção: o umount serviu para marcar o lugar.
sed -i '/^  - umount/d' calamares/settings.conf

# O "sistema recém-instalado": uma cópia da live, com o programa, como faz o unpackfs.
mkdir -p /new/target; cd /new/target; mkdir -p usr etc proc sys dev run tmp opt var/lib
for d in bin sbin lib lib64; do ln -s usr/$d $d; done
cp -a /new/opt/. opt/
for d in usr etc; do mkdir -p /rw/t$d /rw/t${d}w /rw/copy-$d; cp -a /rw/$d/. /rw/copy-$d/; mount -t overlay -o lowerdir=/rw/copy-$d:/lower/$d,upperdir=/rw/t$d,workdir=/rw/t${d}w o /new/target/$d || say "mount|target-$d"; done
mount -t tmpfs t /new/target/run; for d in proc dev; do mount -o bind /$d /new/target/$d; done

say boot
mkdir -p /new/home/bros; cp -r /new/etc/skel/. /new/home/bros/ 2>/dev/null
chroot /new chown -R 1000:1000 /home/bros
cat >/new/etc/xdg/autostart/zz-probe.desktop <<'T'
[Desktop Entry]
Type=Application
Name=Probe
Exec=/bin/bash /probe/guest.sh
T
cd /; umount /new/dev/pts 2>/dev/null
for d in proc sys dev; do mount -o move /$d /new/$d; done
exec switch_root /new /usr/lib/systemd/systemd </new/dev/console >/new/dev/console 2>&1
