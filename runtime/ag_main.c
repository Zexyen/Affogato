/* affogato-game: the runtime is libaffogato.so beside this program (boot.c ag_host_main), so the whole of it can be
 * prebuilt; the launcher starts this when it cannot load the library itself. */
int ag_host_main(int argc, char **argv);
int main(int argc, char **argv) { return ag_host_main(argc, argv); }
