UNAME_S := $(shell uname -s)

NASM = nasm
GENISO = genisoimage

ifeq ($(UNAME_S),Darwin)
    CC   = i686-elf-gcc
    LD   = i686-elf-ld
    AR   = i686-elf-ar
    GRUB_MKRESCUE = $(shell command -v i686-elf-grub-mkrescue 2>/dev/null || echo grub-mkrescue)
    QEMU_DISPLAY = -display cocoa,zoom-to-fit=on,full-screen=on
	QEMU_ACCEL = -cpu max -smp cpus=4,cores=4
else
    CC   = gcc
    LD   = ld
    AR   = ar
    GRUB_MKRESCUE = grub-mkrescue
    QEMU_ACCEL   = -enable-kvm
	QEMU_DISPLAY = -display gtk,zoom-to-fit=on,full-screen=off
endif

NASM_FLAGS = -f elf32
GCC_INC := $(shell $(CC) -m32 -print-file-name=include)
CFLAGS = -m32 -ffreestanding -c -fno-builtin -nostdinc -isystem $(GCC_INC) -I. $(PROJECT_INCLUDE_DIRS)
LD_FLAGS = -m elf_i386 -T link.ld
USER_CFLAGS = -m32 -ffreestanding -c -fno-builtin -nostdinc -isystem $(GCC_INC) -nostdlib -fno-pic -fno-stack-protector -fno-tree-loop-distribute-patterns -Iuser
USER_LIB_OBJ = user/sys.o user/mem.o user/io.o

PROJECT_INCLUDE_DIRS = -Iarch -Imm -Ikernel -Idrivers -Ifs -Ishell -Iapps -Ilib
PROJECT_SOURCE_DIRS = arch mm kernel drivers fs shell apps lib
C_SRC := $(foreach dir,$(PROJECT_SOURCE_DIRS),$(wildcard $(dir)/*.c))
ASM_SRC := $(wildcard arch/*.s)
OBJ := $(C_SRC:.c=.o) $(ASM_SRC:.s=.o)
ISO_DIR = iso
GRUB_DIR = $(ISO_DIR)/boot/grub
ISO = os.iso
KERNEL = ./kernel.elf

all: $(ISO)

%.o: %.c
	$(CC) $(CFLAGS) $< -o $@

%.o: %.s
	$(NASM) $(NASM_FLAGS) $< -o $@

.PHONY: user
user: user/libu.a user/crt0.o

user/%.o: user/%.c
	$(CC) $(USER_CFLAGS) $< -o $@

user/crt0.o: user/crt0.s
	$(NASM) $(NASM_FLAGS) $< -o $@

user/libu.a: $(USER_LIB_OBJ)
	$(AR) rcs $@ $^

user/%.elf: user/%.o user/crt0.o user/libu.a
	$(LD) -m elf_i386 -Ttext 0x08048000 -o $@ user/crt0.o $< user/libu.a

kernel.elf: $(OBJ)
	$(LD) $(LD_FLAGS) $(OBJ) -o $(KERNEL)

$(ISO): $(KERNEL)
	rm -rf $(ISO_DIR)
	mkdir -p $(ISO_DIR)/boot/grub
	cp $(KERNEL) $(ISO_DIR)/boot/
	echo "set timeout=5" > $(ISO_DIR)/boot/grub/grub.cfg
	echo "insmod all_video" >> $(ISO_DIR)/boot/grub/grub.cfg
	echo "set default=1" >> $(ISO_DIR)/boot/grub/grub.cfg

	#GRAPHICAL MODE
	echo "menuentry 'Crusader OS' {" >> $(ISO_DIR)/boot/grub/grub.cfg
	echo "  set gfxpayload=800x600x32" >> $(ISO_DIR)/boot/grub/grub.cfg
	echo "  multiboot /boot/kernel.elf" >> $(ISO_DIR)/boot/grub/grub.cfg
	echo "  boot" >> $(ISO_DIR)/boot/grub/grub.cfg
	echo "}" >> $(ISO_DIR)/boot/grub/grub.cfg
	$(GRUB_MKRESCUE) -o $(ISO) $(ISO_DIR)

clean:
	rm -f *.o $(OBJ) $(KERNEL) $(ISO)
	rm -f user/*.o user/*.a user/*.elf
	rm -rf $(ISO_DIR)
	-rm -f disk.img
	-rm -f disk2.img

run:
	qemu-system-i386 -cdrom os.iso -boot d \
		-device ahci,id=ahci0 \
		-drive file=disk.img,format=raw,if=none,id=drive0 \
		-device ide-hd,drive=drive0,bus=ahci0.0 \
		-drive file=disk2.img,format=raw,if=none,id=drive1 \
		-device ide-hd,drive=drive1,bus=ahci0.1 \
		-m 8G -vga std $(QEMU_ACCEL) \
		$(QEMU_DISPLAY) \
		-d int,cpu_reset,guest_errors,unimp -D /tmp/qemu-debug.log
		

dd_second:
	dd if=/dev/zero of=disk2.img bs=1M count=64 status=progress
dd32:
	dd if=/dev/zero of=disk.img bs=1M count=32 status=progress
dd128:
	dd if=/dev/zero of=disk.img bs=1M count=128 status=progress
dd4:
	dd if=/dev/zero of=disk.img bs=1M count=4 status=progress
dd1:
	dd if=/dev/zero of=disk.img bs=1GB count=1 status=progress
hd:
	hexdump -C disk.img | less
a:
	make clean
	make dd128
	make dd_second
	make 
	make run
	FINISHED
d: 	
	qemu-system-i386 -cdrom os.iso -no-reboot -d int,cpu_reset