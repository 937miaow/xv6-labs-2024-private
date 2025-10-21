#include "kernel/types.h"
#include "kernel/fcntl.h"
#include "user/user.h"
#include "kernel/riscv.h"

int main(int argc, char *argv[])
{
  // your code here.  you should write the secret to fd 2 using write
  // (e.g., write(2, secret, 8)

  char *mem = sbrk(PGSIZE * 17);

  // why 16? plz watch https://www.youtube.com/watch?v=8wq1BcXhjp4
  // thats particularly wonderful
  // i just want to say wtf???
  mem = mem + (8 * PGSIZE) + 16;

  write(2, mem, 8);

  exit(1);
}
