# Testar o promptOS 2000 em PCs UEFI x86_64

## O que esta etapa habilita

O kernel atual continua sendo **x86 de 32 bits**. A mudança adiciona uma imagem GRUB híbrida que pode iniciar pelo firmware UEFI x86_64 (e também manter o caminho BIOS legado), sem fingir que o kernel já foi portado para 64 bits.

O GRUB usa o GOP do UEFI para manter o framebuffer e entrega as informações de vídeo ao kernel pelo protocolo Multiboot. O kernel continua inicializando GDT/IDT, vídeo, teclado/mouse PS/2 e armazenamento conforme os drivers existentes.

## Dependências no Arch Linux

```bash
sudo pacman -S --needed grub xorriso mtools dosfstools nasm gcc make
```

Confirme que o GRUB EFI está instalado:

```bash
test -d /usr/lib/grub/x86_64-efi && echo "GRUB UEFI OK"
```

## Gerar a ISO UEFI

Na pasta do projeto:

```bash
make clean
make uefi-iso
```

O resultado é `promptos-uefi.iso`. A regra verifica o cabeçalho Multiboot do kernel e se a ISO anuncia uma imagem de boot EFI.

## Preparar o pendrive

**Atenção: o comando abaixo apaga completamente o dispositivo escolhido.** Identifique o pendrive com `lsblk` e confira o caminho antes de executar.

A forma mais simples é gravar a ISO com uma ferramenta como `dd` (substitua `/dev/sdX` pelo dispositivo inteiro do pendrive, nunca por uma partição):

```bash
sudo dd if=promptos-uefi.iso of=/dev/sdX bs=4M status=progress conv=fsync
```

Também é possível usar Rufus no Windows, escolhendo gravação em modo DD quando solicitado. Faça o primeiro teste em um pendrive separado, sem instalar nada no disco interno.

## Configuração do firmware

1. Reinicie e abra o menu de boot da placa-mãe.
2. Selecione a entrada UEFI do pendrive (não a entrada Legacy/CSM).
3. Desative temporariamente o Secure Boot: esta imagem GRUB/kernel não é assinada.
4. Não altere AHCI/RAID/CSM do disco do sistema apenas para testar o promptOS.

## Testar primeiro em máquina virtual

Com OVMF instalado, descubra o caminho do firmware na distro e rode:

```bash
qemu-system-x86_64 \
  -machine q35 -m 512M \
  -drive if=pflash,format=raw,readonly=on,file=/CAMINHO/OVMF_CODE.fd \
  -cdrom promptos-uefi.iso
```

O caminho de `OVMF_CODE.fd` varia conforme a distribuição.

## Limitações conhecidas do hardware nesta versão

- O kernel ainda é **32-bit**; isso é compatibilidade de boot em firmware UEFI x86_64, não um kernel x86_64 nativo.
- O armazenamento implementado atualmente usa ATA PIO legado e a leitura BIOS INT 13h. Em UEFI, a leitura BIOS não existe; por isso o caminho INT 13h não pode ser usado. A detecção ATA PIO ainda pode funcionar se o controlador expuser uma interface IDE compatível.
- Muitos PCs atuais expõem SATA/NVMe por AHCI/NVMe, não por IDE legado. Nesses equipamentos o desktop pode iniciar, mas o disco pode não aparecer no Explorer. O próximo passo de armazenamento é implementar PCI + AHCI e depois NVMe.
- Teclado e mouse atuais dependem dos controladores PS/2. Alguns notebooks e PCs USB-only podem não fornecer esses dispositivos; será necessário suporte USB HID.
- Placas de vídeo com GOP devem fornecer framebuffer compatível. O modo de vídeo pode variar entre firmwares.

Se a máquina não iniciar, registre a mensagem exibida, modelo do PC/placa-mãe e se o boot selecionado foi explicitamente UEFI. Não teste inicialmente com o disco interno como alvo de gravação.
