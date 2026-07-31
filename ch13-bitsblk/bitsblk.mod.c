#include <linux/module.h>
#define INCLUDE_VERMAGIC
#include <linux/build-salt.h>
#include <linux/elfnote-lto.h>
#include <linux/export-internal.h>
#include <linux/vermagic.h>
#include <linux/compiler.h>

#ifdef CONFIG_UNWINDER_ORC
#include <asm/orc_header.h>
ORC_HEADER;
#endif

BUILD_SALT;
BUILD_LTO_INFO;

MODULE_INFO(vermagic, VERMAGIC_STRING);
MODULE_INFO(name, KBUILD_MODNAME);

__visible struct module __this_module
__section(".gnu.linkonce.this_module") = {
	.name = KBUILD_MODNAME,
	.init = init_module,
#ifdef CONFIG_MODULE_UNLOAD
	.exit = cleanup_module,
#endif
	.arch = MODULE_ARCH_INIT,
};

#ifdef CONFIG_RETPOLINE
MODULE_INFO(retpoline, "Y");
#endif



static const struct modversion_info ____versions[]
__used __section("__versions") = {
	{ 0x3d8beb24, "blk_mq_alloc_tag_set" },
	{ 0xb5a459dc, "unregister_blkdev" },
	{ 0x999e8297, "vfree" },
	{ 0x5b8239ca, "__x86_return_thunk" },
	{ 0x4e633030, "__blk_mq_alloc_disk" },
	{ 0x656e4a6e, "snprintf" },
	{ 0xb9565be2, "set_capacity" },
	{ 0x80af4706, "device_add_disk" },
	{ 0x122c3a7e, "_printk" },
	{ 0x1d24c881, "___ratelimit" },
	{ 0xda76c0a, "put_disk" },
	{ 0x5f94fb81, "blk_mq_free_tag_set" },
	{ 0x64584774, "del_gendisk" },
	{ 0x523fc8a1, "blk_mq_start_request" },
	{ 0x97651e6c, "vmemmap_base" },
	{ 0x7cd8d75e, "page_offset_base" },
	{ 0xf967afe5, "blk_mq_end_request" },
	{ 0x479b90bb, "param_ops_int" },
	{ 0xbdfb6dbb, "__fentry__" },
	{ 0x40a9b349, "vzalloc" },
	{ 0x720a27a7, "__register_blkdev" },
	{ 0xe2fd41e5, "module_layout" },
};

MODULE_INFO(depends, "");


MODULE_INFO(srcversion, "C1DAD0B73CC3310991702E1");
