#define _LARGEFILE_SOURCE
#define _LARGEFILE64_SOURCE
#define _GNU_SOURCE
#include <errno.h>

#include "ibm.h"
#include "hdd_file.h"
#include "sound_drives.h"
#include "ramdisk/ramdisk.h"
#include "minivhd/minivhd.h"
#include "minivhd/minivhd_util.h"
#include "hdd_hostdisk.h"
/* Shows a message box (sdl2-host.c). */
void sdl_host_message(const char *title, const char *format, ...);

#if defined(__APPLE__) && defined(__MACH__)
        #define fseeko64 fseeko
#endif

bool is_ramdisk_file(const char *fn) {
        const char *ext1 = ".rdimg";
        const char *ext2 = ".rdvhd";
        int ext_len = 6;
        int len = strlen(fn);

        if (len < ext_len)
                return false;

        const char *extp = fn + (len - ext_len);
        return (strncmp(extp, ext1, ext_len) == 0) ||
                (strncmp(extp, ext2, ext_len) == 0);
}

void hdd_load_ext(hdd_file_t *hdd, const char *fn, int spt, int hpc, int tracks, int read_only) {
        int requested_read_only = read_only;
        bool is_ramdisk = is_ramdisk_file(fn);

        hdd->sound_id = -1;

        if (hostdisk_is_device_path(fn)) {
                /* A physical disk of the host, such as a CompactFlash card. */
                char err[256] = "";
                uint64_t want = (uint64_t)spt * hpc * tracks;
                hostdisk_t *d = hostdisk_open(fn, read_only, err, sizeof(err));
                if (d && want > hostdisk_sectors(d)) {
                        snprintf(err, sizeof(err), "The geometry set for it (%i cylinders, %i heads, %i sectors) is larger than the disk",
                                 tracks, hpc, spt);
                        hostdisk_close(d);
                        d = NULL;
                }
                if (!d) {
                        pclog("Cannot open host disk '%s': %s\n", fn, err);
                        sdl_host_message("MetaPC error", "Cannot use the disk %s as a hard disk:\n%s", fn, err);
                        hdd->f = NULL;
                        return;
                }
                hdd->f = (void *)d;
                hdd->img_type = HDD_IMG_HOSTDISK;
                hdd->spt = spt;
                hdd->hpc = hpc;
                hdd->tracks = tracks;
                hdd->sectors = spt * hpc * tracks;
                hdd->read_only = read_only;
                return;
        }

        if (is_ramdisk)
                read_only = 1;

        if (hdd->f == NULL) {
                /* Try to open existing hard disk image */
                if (read_only)
                        hdd->f = (void *)fopen(fn, "rb");
                else
                        hdd->f = (void *)fopen(fn, "rb+");
                if (hdd->f != NULL) {
                        hdd->img_type = HDD_IMG_RAW;

                        /* Check if the file we opened is a VHD */
                        if (mvhd_file_is_vhd((FILE *)hdd->f)) {
                                int err;
                                fclose((FILE *)hdd->f);
                                MVHDMeta *vhdm = mvhd_open(fn, (bool)read_only, &err);
                                if (vhdm == NULL) {
                                        hdd->f = NULL;
                                        if (err == MVHD_ERR_FILE) {
                                                pclog("Cannot open VHD file '%s' : %s", fn, strerror(mvhd_errno));
                                        } else {
                                                pclog("Cannot open VHD file '%s' : %s", fn, mvhd_strerr(err));
                                        }
                                        return;
                                }
                                /*else if (err == MVHD_ERR_TIMESTAMP)
                                {
                                        pclog("VHD: Parent/child timestamp mismatch");
                                        mvhd_close(vhdm);
                                        hdd->f = NULL;
                                        return;
                                }*/ // FIX: This is to see if this resolves Issue #59
                                hdd->f = (void *)vhdm;
                                hdd->img_type = HDD_IMG_VHD;
                        }
                } else {
                        /* Failed to open existing hard disk image */
                        if (errno == ENOENT && !read_only) {
                                /* Failed because it does not exist,
                                   so try to create new file */
                                hdd->f = (void *)fopen(fn, "wb+");
                                if (hdd->f == NULL) {
                                        pclog("Cannot create file '%s': %s", fn, strerror(errno));
                                        return;
                                }
                        } else {
                                /* Failed for another reason */
                                pclog("Cannot open file '%s': %s", fn, strerror(errno));
                                return;
                        }
                        hdd->img_type = HDD_IMG_RAW;
                }
        }
        if (hdd->img_type == HDD_IMG_VHD) {
                MVHDMeta *vhdm = (MVHDMeta *)hdd->f;
                MVHDGeom geom = mvhd_get_geometry(vhdm);
                hdd->spt = geom.spt;
                hdd->hpc = geom.heads;
                hdd->tracks = geom.cyl;
        } else if (hdd->img_type == HDD_IMG_RAW) {
                hdd->spt = spt;
                hdd->hpc = hpc;
                hdd->tracks = tracks;
        }
        hdd->sectors = hdd->spt * hdd->hpc * hdd->tracks;
        hdd->read_only = read_only;

        if (is_ramdisk) {
                ramdisk_t *ramdisk = ramdisk_init();
                if (ramdisk == NULL) {
                        pclog("Cannot initialize ramdisk '%s' : %s", fn, strerror(errno));
                        return;
                }

                // prepare ramdisk buffer to have enough space for whole raw image
                size_t size = (size_t)hdd->sectors * 512 + 1;
                if (ramdisk_set_size(ramdisk, size) < 0) {
                        ramdisk_free(ramdisk);
                        pclog("Cannot set ramdisk '%s' size to %llu: %s", fn, (unsigned long long)size, strerror(errno));
                        return;
                }

                if (hdd->img_type == HDD_IMG_RAW) {
                        if (ramdisk_load_file(ramdisk, (FILE *)hdd->f) < 0) {
                                pclog("Cannot load ramdisk from file '%s' : %s", fn, strerror(errno));
                                ramdisk_free(ramdisk);
                                return;
                        }
                        fclose((FILE *)hdd->f);
                } else if (hdd->img_type == HDD_IMG_VHD) {
                        char *rd_buf;
                        size_t rd_buf_size;

                        // get temporary buffer from beginning of disk (cursor is at 0)
                        if (ramdisk_get_cursor_mem(ramdisk, &rd_buf, &rd_buf_size) < 0) {
                                pclog("Unable to get ramdisk cursor memory pointer '%s'", fn);
                                ramdisk_free(ramdisk);
                                return;
                        }

                        // immediately read all sectors from VHD to our raw ramdisk memory
                        if (mvhd_read_sectors((MVHDMeta *)hdd->f, 0, hdd->sectors, rd_buf) < 0) {
                                pclog("Unable to read VHD image sectors to ramdisk '%s'", fn);
                                ramdisk_free(ramdisk);
                                return;
                        }
                        mvhd_close((MVHDMeta *)hdd->f);
                } else {
                        pclog("Unsupported HDD image type for ramdisk '%s'", fn);
                        ramdisk_free(ramdisk);
                        return;
                }

                hdd->f = (void *)ramdisk;
                hdd->img_type = HDD_IMG_RAW_RAM;
                hdd->read_only = requested_read_only;
        }

}

void hdd_load(hdd_file_t *hdd, int d, const char *fn) {
        hdd_load_ext(hdd, fn, hdc[d].spt, hdc[d].hpc, hdc[d].tracks, 0);
        if (hdd->f) {
                hdd->sound_id = d;
                drivesnd_hdd_attach(d, hdd->tracks, (uint64_t)hdd->sectors * 512);
        }
}

/* How many of the nr_sectors from offset on are inside the disk. The guest
   can ask for any sector, also one before the first (CHS sector 0). */
static int hdd_sectors_inside(const hdd_file_t *hdd, int offset, int nr_sectors) {
        if (offset < 0 || offset >= hdd->sectors || nr_sectors <= 0)
                return 0;
        if ((hdd->sectors - offset) < nr_sectors)
                return hdd->sectors - offset;
        return nr_sectors;
}

int hdd_sectors_available(hdd_file_t *hdd, int offset, int nr_sectors) {
        if (hdd->img_type == HDD_IMG_VHD) {
                /* The size of a VHD can be over its geometry. */
                uint64_t total = mvhd_get_current_size((MVHDMeta *)hdd->f) / 512;
                if (offset < 0 || (uint64_t)offset >= total || nr_sectors <= 0)
                        return 0;
                return (total - offset) < (uint64_t)nr_sectors ? (int)(total - offset) : nr_sectors;
        }
        return hdd_sectors_inside(hdd, offset, nr_sectors);
}

static void hdd_sound_access(hdd_file_t *hdd, int offset) {
        int per_cyl = hdd->spt * hdd->hpc;

        if (hdd->sound_id >= 0 && per_cyl > 0)
                drivesnd_hdd_access(hdd->sound_id, offset / per_cyl);
}

void hdd_close(hdd_file_t *hdd) {
        if (hdd->f) {
                if (hdd->img_type == HDD_IMG_VHD)
                        mvhd_close((MVHDMeta *)hdd->f);
                else if (hdd->img_type == HDD_IMG_RAW)
                        fclose((FILE *)hdd->f);
                else if (hdd->img_type == HDD_IMG_RAW_RAM)
                        ramdisk_free((ramdisk_t *)hdd->f);
                else if (hdd->img_type == HDD_IMG_HOSTDISK)
                        hostdisk_close((hostdisk_t *)hdd->f);
        }
        hdd->img_type = HDD_IMG_RAW;
        hdd->f = NULL;
}

int hdd_read_sectors(hdd_file_t *hdd, int offset, int nr_sectors, void *buffer) {
        hdd_sound_access(hdd, offset);
        if (hdd->img_type == HDD_IMG_HOSTDISK) {
                int transfer_sectors = hdd_sectors_inside(hdd, offset, nr_sectors);
                if (transfer_sectors > 0 && hostdisk_read((hostdisk_t *)hdd->f, offset, transfer_sectors, buffer))
                        return 1;
                return nr_sectors != transfer_sectors;
        }
        if (hdd->img_type == HDD_IMG_VHD) {
                return mvhd_read_sectors((MVHDMeta *)hdd->f, offset, nr_sectors, buffer);
        } else if (hdd->img_type == HDD_IMG_RAW ||
                        hdd->img_type == HDD_IMG_RAW_RAM) {
                off_t addr;
                int transfer_sectors = hdd_sectors_inside(hdd, offset, nr_sectors);

                if (transfer_sectors == 0)
                        return nr_sectors != 0;
                addr = (uint64_t)offset * 512;

                if (hdd->img_type == HDD_IMG_RAW) {
                        fseeko64((FILE *)hdd->f, addr, SEEK_SET);
                        size_t got = fread(buffer, 1, (size_t)transfer_sectors * 512, (FILE *)hdd->f);
                        /* A file shorter than the disk: the rest was never written. */
                        memset((uint8_t *)buffer + got, 0, (size_t)transfer_sectors * 512 - got);
                } else if (hdd->img_type == HDD_IMG_RAW_RAM) {
                        ramdisk_t *ramdisk = (ramdisk_t *)hdd->f;
                        ramdisk_seek(ramdisk, addr, SEEK_SET);
                        ramdisk_read(ramdisk, buffer, transfer_sectors * 512);
                } else
                        return 1;

                if (nr_sectors != transfer_sectors)
                        return 1;
                return 0;
        }
        /* Keep the compiler happy */
        return 1;
}

int hdd_write_sectors(hdd_file_t *hdd, int offset, int nr_sectors, void *buffer) {
        hdd_sound_access(hdd, offset);
        if (hdd->img_type == HDD_IMG_HOSTDISK) {
                int transfer_sectors = hdd_sectors_inside(hdd, offset, nr_sectors);
                if (hdd->read_only)
                        return 1;
                if (transfer_sectors > 0 && hostdisk_write((hostdisk_t *)hdd->f, offset, transfer_sectors, buffer))
                        return 1;
                return nr_sectors != transfer_sectors;
        }
        if (hdd->img_type == HDD_IMG_VHD) {
                return mvhd_write_sectors((MVHDMeta *)hdd->f, offset, nr_sectors, buffer);
        } else if (hdd->img_type == HDD_IMG_RAW ||
                        hdd->img_type == HDD_IMG_RAW_RAM) {
                off_t addr;
                int transfer_sectors = hdd_sectors_inside(hdd, offset, nr_sectors);

                if (hdd->read_only)
                        return 1;

                if (transfer_sectors == 0)
                        return nr_sectors != 0;
                addr = (uint64_t)offset * 512;

                if (hdd->img_type == HDD_IMG_RAW) {
                        fseeko64((FILE *)hdd->f, addr, SEEK_SET);
                        fwrite(buffer, transfer_sectors * 512, 1, (FILE *)hdd->f);
                } else if (hdd->img_type == HDD_IMG_RAW_RAM) {
                        ramdisk_t *ramdisk = (ramdisk_t *)hdd->f;
                        ramdisk_seek(ramdisk, addr, SEEK_SET);
                        ramdisk_write(ramdisk, buffer, transfer_sectors * 512);
                } else
                        return 1;

                if (nr_sectors != transfer_sectors)
                        return 1;
                return 0;
        }
        /* Keep the compiler happy */
        return 1;
}

int hdd_format_sectors(hdd_file_t *hdd, int offset, int nr_sectors) {
        hdd_sound_access(hdd, offset);
        if (hdd->img_type == HDD_IMG_HOSTDISK) {
                uint8_t zero_buffer[512];
                memset(zero_buffer, 0, 512);
                if (hdd->read_only)
                        return 1;
                for (int c = 0; c < nr_sectors; c++) {
                        if (!hdd_sectors_inside(hdd, offset + c, 1))
                                return 1;
                        if (hostdisk_write((hostdisk_t *)hdd->f, offset + c, 1, zero_buffer))
                                return 1;
                }
                return 0;
        }
        if (hdd->img_type == HDD_IMG_VHD) {
                return mvhd_format_sectors((MVHDMeta *)hdd->f, offset, nr_sectors);
        } else if (hdd->img_type == HDD_IMG_RAW ||
                        hdd->img_type == HDD_IMG_RAW_RAM) {
                off_t addr;
                int c;
                uint8_t zero_buffer[512];
                int transfer_sectors = hdd_sectors_inside(hdd, offset, nr_sectors);

                if (hdd->read_only)
                        return 1;

                memset(zero_buffer, 0, 512);

                if (transfer_sectors == 0)
                        return nr_sectors != 0;
                addr = (uint64_t)offset * 512;

                if (hdd->img_type == HDD_IMG_RAW) {
                        fseeko64((FILE *)hdd->f, addr, SEEK_SET);
                        for (c = 0; c < transfer_sectors; c++)
                                fwrite(zero_buffer, 512, 1, (FILE *)hdd->f);
                } else if (hdd->img_type == HDD_IMG_RAW_RAM) {
                        ramdisk_t *ramdisk = (ramdisk_t *)hdd->f;
                        ramdisk_seek(ramdisk, addr, SEEK_SET);
                        for (c = 0; c < transfer_sectors; c++)
                                ramdisk_write(ramdisk, zero_buffer, 512);
                } else
                        return 1;

                if (nr_sectors != transfer_sectors)
                        return 1;
                return 0;
        }
        /* Keep the compiler happy */
        return 1;
}
