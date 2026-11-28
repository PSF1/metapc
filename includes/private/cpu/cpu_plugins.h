#ifndef _CPU_PLUGINS_H_
#define _CPU_PLUGINS_H_

/*Names for the CPU types and the CPU tables, and adding CPU models to the
  tables at run time, so CPU plugins can refer to them and extend them.*/

#include <pcem/cpu.h>

/*CPU_8088 .. CPU_CYRIX_III from a name ("8088", "K6-2+", ...), or -1.*/
int cpu_type_from_name(const char *name);

/*The name of a CPU type, or NULL.*/
const char *cpu_type_name(int type);

/*The current contents of a CPU table, by the name of its array without the
  "cpus_" prefix ("8088", "K6_SS7", ...), or NULL. The array ends with an
  entry whose cpu_type is -1.*/
CPU *cpu_table_get(const char *table);

/*Add a model at the end of a CPU table. Every machine that offers the table
  offers the new model too. Machine configurations store the position of the
  CPU in its table, so models are only ever added at the end. Returns the
  model's position, or -1 with *error set.*/
int cpu_table_add(const char *table, const CPU *model, const char **error);

#endif /* _CPU_PLUGINS_H_ */
