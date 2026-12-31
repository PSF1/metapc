#ifndef _SCSI_CD_H_
#define _SCSI_CD_H_
extern scsi_device_t scsi_cd;

#define MAX_CD_SPEED 72
int cd_get_speed(int i);
void cd_set_speed(int speed);

extern int cd_speed;
/* Recorder models: writes take the time they would at the write speed. */
extern int cd_write_pacing;

#define MAX_CD_MODEL 16

#define CD_MODEL_INTERFACE_ALL                                                                                                   \
        0 // even when controller is not IDE and not SCSI (to always have the PCemCD model as default, even when not selectable)
#define CD_MODEL_INTERFACE_IDE 1
#define CD_MODEL_INTERFACE_SCSI 2

char *cd_get_model(int i);
char *cd_get_config_model(int i);
void cd_set_model(char *model);
int cd_get_model_interfaces(int i);
int cd_get_model_speed(int i);
/* The most a recorder model writes at, in x; 0 for a drive that only reads. */
int cd_get_model_write_speed(int i);
/* The most a DVD recorder model writes DVDs at, in x of 1385 kB/s; 0 for a drive that writes no DVDs. */
int cd_get_model_dvd_write_speed(int i);
/* The same for dual layer discs. */
int cd_get_model_dl_write_speed(int i);
/* 1 if the model named (as cd_model) is a recorder. */
int cd_model_is_recorder(char *model);
/* 1 if the model named (as cd_model) is a recorder of that media (CD_MEDIA_*). */
int cd_model_writes(char *model, int media);
char *cd_model_to_config(char *model);
char *cd_model_from_config(char *config);

extern char *cd_model;

#endif /* _SCSI_CD_H_ */
