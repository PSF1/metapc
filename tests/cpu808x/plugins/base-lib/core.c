/*Test plugin core shared by the plugins built on test-base-lib: adds the
  cycles it is given, times test_step(), to MetaPC's instruction count;
  metapc_cpu_run() (for the multiprocessor scheduler) adds 1000.*/
extern int metapc_ins;

int test_step(void);

void metapc_cpu_exec(int cycs) { metapc_ins += cycs * test_step(); }

void metapc_cpu_run(void) { metapc_ins += 1000; }
