#ifndef _HDD_FILE_H_
#define _HDD_FILE_H_
typedef enum hdd_img_type {
        HDD_IMG_RAW,
        HDD_IMG_VHD,
        HDD_IMG_RAW_RAM,
        HDD_IMG_HOSTDISK, /*physical disk of the host, see hdd_hostdisk.h*/
} hdd_img_type;

typedef struct hdd_file_t {
        void *f;
        int spt;
        int hpc;
        int tracks;
        int sectors;
        int read_only;
        hdd_img_type img_type;
        int sound_id; /*hdc[] index for drive sounds, -1 = silent*/
} hdd_file_t;

void hdd_load(hdd_file_t *hdd, int d, const char *fn);
void hdd_load_ext(hdd_file_t *hdd, const char *fn, int spt, int hpc, int tracks, int read_only);
void hdd_close(hdd_file_t *hdd);
/*How many of the nr_sectors from offset on the disk has (0 if it does not have the first)*/
int hdd_sectors_available(hdd_file_t *hdd, int offset, int nr_sectors);
int hdd_read_sectors(hdd_file_t *hdd, int offset, int nr_sectors, void *buffer);
int hdd_write_sectors(hdd_file_t *hdd, int offset, int nr_sectors, void *buffer);
int hdd_format_sectors(hdd_file_t *hdd, int offset, int nr_sectors);

#endif /* _HDD_FILE_H_ */
