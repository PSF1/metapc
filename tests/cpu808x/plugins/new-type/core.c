/*Test plugin core: adds twice the cycles it is given to MetaPC's
  instruction count, so the test can tell it from the other test cores.*/
extern int metapc_ins;

void metapc_cpu_exec(int cycs) { metapc_ins += 2 * cycs; }
