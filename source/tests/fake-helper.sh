#!/bin/sh
# Faz o papel do helper no tst_translations.cpp: responde a cada pedido com o caso que
# mais enche a tela. Não olha nenhum disco.
answer() { printf '{"version":1,"id":%s,"type":"%s",%s}\n' "$id" "$1" "$2"; }
unlock() { answer question '"question":'"$1"',"code":"unlock","options":[],"data":{"device":"/dev/nvme0n1p3","size":240000000000,"model":"Samsung SSD 980","folder":"'"$2"'","wrong":'"$3"'}'; }
result() { answer result "\"data\":$1"; }
checks='{"repairsBlocked":false,"recommended":["R1","R2","R3","R8","R4","R5"],"undo":{"name":"20260102-030405","repair":"R5","date":"2026-01-02T03:04:05Z","state":"done"},"checks":[
{"id":"D1","status":"problem","code":"failing"},{"id":"D2","status":"unknown","code":"encryptedSwap"},{"id":"D3","status":"problem","code":"needsAttention","repair":"R1","data":{"folders":["/","/home"]}},
{"id":"D4","status":"problem","code":"full","repair":"R2","data":{"places":[{"place":"/","free":1024},{"place":"/boot","free":2048}]}},{"id":"D5","status":"problem","code":"missing","repair":"R3","data":{"entries":[{"mountPoint":"/home"},{"swap":true}]}},
{"id":"D6","status":"problem","code":"incomplete","repair":"R4"},{"id":"D7","status":"problem","code":"noInitramfs","repair":"R4"},{"id":"D8","status":"problem","code":"otherDisk","repair":"R5"},{"id":"D9","status":"unknown","code":"biosSession"},
{"id":"D10","status":"problem","code":"notInMenu","repair":"R5"},{"id":"D11","status":"ok","code":"ok"},{"id":"D12","status":"problem","code":"exposedKey","repair":"R8"},{"id":"D13","status":"problem","code":"outdated","repair":"R8"},
{"id":"D14","status":"problem","code":"refused","repair":"R8","data":{"folders":["/","/home"]}},{"id":"D15","status":"ok","code":"keyboard"}]}'
disk='"size":240000000000,"model":"Samsung SSD 980"'
plan='{"plan":"p","warnings":["mayLoseFiles","losesSession","diskFailing"],
"refused":[{"repair":"R5","blockers":["biosSession","chooseEfi","filesystem","noSpace"],"uefi":true,"efi":"/dev/sda1","efiChoices":[{"device":"/dev/sda1",'$disk'},{"device":"/dev/sdb1",'$disk',"windows":true}]}],"steps":[
{"repair":"R0","blockers":[]},
{"repair":"R1","blockers":[],"folders":["/","/home"],"attention":["/","/home"],"force":true,"needed":true,"commands":["/usr/sbin/e2fsck -f -y /dev/vda2"]},
{"repair":"R2","blockers":[],"items":[{"id":"packages","bytes":1048576,"selected":true},{"id":"logs","bytes":1048576,"selected":true},{"id":"kernels","bytes":2097152,"selected":true,"kernels":["6.12.48+deb13-amd64","6.12.57+deb13-amd64"]},{"id":"leftovers","bytes":2048,"selected":true}],
 "places":[{"place":"/","free":1024,"after":4194304,"enough":false},{"place":"/boot","free":1024,"after":4194304,"enough":false}],"largest":[{"path":"ana/Vídeos","bytes":1073741824}]},
{"repair":"R3","blockers":[],"changes":[{"mountPoint":"none","swap":true,"partition":{"device":"/dev/vda5",'$disk'}},{"mountPoint":"/dados","optional":true}],"notFound":["/home"],"resume":true,
 "choices":[{"id":"4","mountPoint":"/home","chosen":"","candidates":[{"device":"/dev/vda4",'$disk',"contents":["ana"]}]}]},
{"repair":"R8","blockers":[],"header":true,"key":true,"convert":true,"cryptodisk":true,"exposed":true,"packages":["cryptsetup-initramfs"],"keyOptional":true,"destinations":[{"device":"/dev/sdb1","label":"PEN","size":1024}],"notFound":["/home"]},
{"repair":"R4","blockers":[],"unfinished":true},
{"repair":"R5","blockers":[],"uefi":false,"disk":"/dev/sda","diskModel":"Samsung SSD 980","diskSize":240000000000,"entry":true,"windows":true,"fallback":true},
{"repair":"R6","blockers":[],"users":["ana","rui"],"user":"ana"}]}'
while read -r line; do
    id="$(printf '%s' "$line" | sed 's/.*"id":\([0-9]*\).*/\1/')"
    case "$line" in
        *'"type":"scan"'*)
            result '{"systems":[{"device":"/dev/nvme0n1p2","uuid":"a","name":"Br OS","version":"13","users":["ana","rui"],"diskModel":"Samsung SSD 980","size":240000000000,"unsupported":""},{"device":"/dev/nvme0n1p3","uuid":"b","name":"","size":240000000000,"unsupported":"encrypted"},{"device":"/dev/sdb1","uuid":"c","name":"Outro","size":240000000000,"unsupported":"layout"}]}' ;;
        *'"type":"unlock"'*) unlock 1 "" false; read -r line; unlock 2 "/home" true ;;
        *'"type":"diagnose"'*) result "$(printf '%s' "$checks" | tr -d '\n')" ;;
        *'"type":"folders"'*)
            result '{"homes":[{"name":"ana","folders":["Documentos","Vídeos"],"looseFiles":true},{"name":"rui","folders":["Música"]}],"destinations":[{"device":"/dev/sdb1","uuid":"p","label":"PEN","size":32000000000,"free":2048000000}]}' ;;
        *'"destinationUuid"'*)
            result '{"plan":"x1","folder":"Resgate pc 2026-01-02","resuming":true,"files":1234,"bytes":2048000,"needed":3000000,"free":9000000,"enough":true,"linksLost":12,"skipped":{"count":2004,"items":[{"path":"ana/a:b","reason":"name"},{"path":"ana/A","reason":"sameName"},{"path":"ana/filme.iso","reason":"tooLarge"},{"path":"ana/x","reason":"unreadable"}]}}' ;;
        *'"plan":"x1"'*)
            answer progress '"step":"copy","data":{"done":1024000,"total":2048000}'; sleep 0.3
            result '{"folder":"Resgate pc 2026-01-02","bytes":2048000,"failed":{"count":3,"items":[{"path":"ana/ruim","reason":"error"}]}}' ;;
        *'"repairs"'*) result "$(printf '%s' "$plan" | tr -d '\n')" ;;
        *'"plan":"p"'*)
            answer progress '"step":"repair","data":{"repair":"R1","index":1}'
            answer question '"question":1,"code":"network","options":["retry","stop"],"data":{"count":3,"bytes":2048000}'; read -r line
            answer question '"question":2,"code":"removePackages","options":["remove","stop"],"data":{"packages":["plasma-desktop","sddm"]}'; read -r line
            answer question '"question":3,"code":"convertKey","options":["convert","stop"],"data":{}'; read -r line
            result '{"steps":[{"repair":"R0","state":"done"},{"repair":"R1","state":"done","forced":true},{"repair":"R2","state":"done","freed":1048576},{"repair":"R3","state":"done"},{"repair":"R8","state":"failed","code":"E_HEADER_BACKUP"},{"repair":"R4","state":"failed","code":"E_PACKAGES","packages":["a","b"]},{"repair":"R5","state":"notDone"},{"repair":"R6","state":"notDone"}]}' ;;
    esac
done
