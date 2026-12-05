/*Test plugin core: adds the cycles it is given to MetaPC's instruction
  count, so the test can see it run.*/
extern int metapc_ins;

void metapc_cpu_exec(int cycs) { metapc_ins += cycs; }
