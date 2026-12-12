#!/bin/sh
# Multi-user test: run as root inside Nex (serial console).  prints PASS/FAIL lines and "ACCOUNTS OK"
f=0; t(){ if eval "$2" >/tmp/o 2>&1; then echo "PASS $1"; else echo "FAIL $1: $(head -c 120 /tmp/o)"; f=1; fi; }
n(){ if eval "$2" >/tmp/o 2>&1; then echo "FAIL $1 (should have been refused)"; f=1; else echo "PASS $1"; fi; }
useradd -m -s /bin/sh alice; t "useradd -m alice"         '[ -d /home/alice ]'
t "alice owns home"                                       '[ "$(stat -c %u /home/alice)" = 1000 ]'
echo 'alice:secret' | chpasswd; t "password hashed in shadow" 'grep -q "^alice:[$]6[$]" /etc/shadow'
groupadd devs; usermod -aG devs,video alice
t "id alice shows groups"                                 'id alice | grep -q "devs"'
t "groups alice"                                          'groups alice | grep -q video'
t "su sets uid"                                           '[ "$(su alice -c "id -u")" = 1000 ]'
t "su sets gid"                                           '[ "$(su alice -c "id -g")" = 1000 ]'
t "supplementary groups applied"                          'su alice -c "id -G" | grep -q "1001"'
n "alice cannot read /etc/shadow"                         'su alice -c "cat /etc/shadow"'
n "alice cannot write /etc/passwd"                        'su alice -c "echo x >> /etc/passwd"'
t "alice can write her home"                              'su alice -c "echo hi > /home/alice/f && cat /home/alice/f"'
t "new file owned by alice"                               '[ "$(stat -c %u /home/alice/f)" = 1000 ]'
n "alice cannot chown to root"                            'su alice -c "chown root /home/alice/f"'
n "alice cannot kill init"                                'su alice -c "kill -9 1"'
n "alice cannot reboot"                                   'su alice -c "reboot"'
t "suid busybox: applets drop root"                       '[ "$(su alice -c "/bin/busybox id -u")" = 1000 ]'
adduser -D -s /bin/sh bob; t "busybox adduser -D bob"    'grep -q "^bob:" /etc/passwd'
n "bob cannot read alice's private file"                  'chmod 600 /home/alice/f; su bob -c "cat /home/alice/f"'
t "root can"                                              'cat /home/alice/f'
t "touch creates files"                                   'su alice -c "touch /tmp/af" && [ -f /tmp/af ]'
t "sticky /tmp: bob cannot delete alice's file"           '! su bob -c "rm -f /tmp/af" && [ -f /tmp/af ]'
t "setgid dir passes group"                               'mkdir /srv 2>/dev/null; mkdir -p /srv/d && chgrp devs /srv/d && chmod 2775 /srv/d && su alice -c "touch /srv/d/x" && [ "$(stat -c %g /srv/d/x)" = 1001 ]'
t "usermod -L locks"                                      'usermod -L bob; grep "^bob:!" /etc/shadow'
t "userdel -r removes home"                               'userdel -r bob; [ ! -d /home/bob ]'
t "ps shows the owner of a process"                       '(su alice -c "sleep 4" &) ; sleep 2; ps | grep -q "alice"'
echo '# test rule' >> /etc/doas.conf; echo 'permit nopass alice as root cmd id' >> /etc/doas.conf
t "doas: permitted command runs as root"                  '[ "$(su alice -c "doas id -u")" = 0 ]'
n "doas: other commands are refused"                      'su alice -c "doas cat /etc/shadow"'
useradd -m eve; n "doas: users without a rule are refused"            'su eve -c "doas -n id"'
[ $f = 0 ] && echo "ACCOUNTS OK" || echo "ACCOUNTS FAILED"
