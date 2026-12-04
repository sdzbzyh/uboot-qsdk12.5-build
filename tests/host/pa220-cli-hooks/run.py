#!/usr/bin/env python3
"""Compile the real cmd_call patch around the production controller fixture."""
from pathlib import Path
import os, subprocess, tempfile
root = Path(__file__).resolve().parents[3]
patch = (root/'patches/pa220/0009-pa220-cooperative-cli-hooks.patch').read_text()
section = patch.split('diff --git a/u-boot/common/command.c',1)[1].split('diff --git ',1)[0]
hunk = section.split('@@ -493,',1)[1].split('\n',1)[1]
body=[]
for line in hunk.splitlines():
    if line.startswith(' '): body.append(line[1:])
    elif line.startswith('+') and not line.startswith('+++'): body.append(line[1:])
    elif line.startswith('-'): continue
    elif line.startswith('@@'): break
    else: raise ValueError('unexpected diff line: '+line)
assert body[0]=='{' and body[-1]=='\treturn result;', body
# The unified hunk ends at return; the fixed upstream next line is the brace.
body.append('}')
fn='static int cmd_call(cmd_tbl_t *cmdtp, int flag, int argc, char * const argv[])\n'+'\n'.join(body)
fixture = root/'tests/host/http_lifecycle/test_service_lifecycle.c'
source = r'''
#define main old_fixture_main
#include "FIXTURE"
#undef main
#define CONFIG_OCTEON_PA220 1
#define debug(...) ((void)0)
''' .replace('FIXTURE',str(fixture)) + fn + r'''
static unsigned command_calls, observed_depth;
static int nested_result;
static int fake(cmd_tbl_t *p,int f,int n,char * const a[])
{
 (void)p;(void)f;(void)n;(void)a;
 command_calls++; observed_depth=pa220_maintenance.command_depth;
 return 7;
}
static int make_resume_fail(cmd_tbl_t *p,int f,int n,char * const a[])
{ (void)p;(void)f;(void)n;(void)a; fail_eth_init=1; return 7; }
static int nested(cmd_tbl_t *p,int f,int n,char * const a[])
{
 cmd_tbl_t inner={"inner",fake}; char *args[]={"inner"};
 (void)p;(void)f;(void)n;(void)a;
 nested_result=cmd_call(&inner,0,1,args);
 CHECK(pa220_maintenance.command_depth==1);
 return 0;
}
static int web(cmd_tbl_t *p,int f,int n,char * const a[])
{ return do_pa220_web(p,f,n,a); }
int main(void)
{
 cmd_tbl_t ordinary={"ping",fake}, outer={"run",nested};
 cmd_tbl_t help={"help",fake}, pa220={"pa220",web};
 cmd_tbl_t failresume={"other",make_resume_fail};
 char *args[]={"ping"};
 char *status[]={"pa220","web","status"};
 char *stop[]={"pa220","web","stop"};
 char *start[]={"pa220","web","start"};
 unsigned before;
 gd->bd=&bd;
 maintenance_fixture_reset(); command_calls=0;
 CHECK(cmd_call(&ordinary,0,1,args)==7 && command_calls==1);
 CHECK(pa220_maintenance.command_depth==0);
 pa220_maintenance_enter_cli();
 CHECK(pa220_maintenance_status()==PA220_MAINTENANCE_RUNNING);
 before=init_calls; command_calls=0;
 CHECK(cmd_call(&outer,0,1,args)==0 && nested_result==7);
 CHECK(command_calls==1 && observed_depth==2 && init_calls==before+1);
 CHECK(pa220_maintenance_status()==PA220_MAINTENANCE_RUNNING);
 CHECK(cmd_call(&pa220,0,3,status)==CMD_RET_SUCCESS);
 CHECK(cmd_call(&pa220,0,3,stop)==CMD_RET_SUCCESS);
 CHECK(pa220_maintenance_status()==PA220_MAINTENANCE_OFF);
 CHECK(cmd_call(&pa220,0,3,start)==CMD_RET_SUCCESS);
 CHECK(pa220_maintenance_status()==PA220_MAINTENANCE_RUNNING);
 fail_env_name="ethact"; fail_env_once=1; before=command_calls;
 CHECK(cmd_call(&ordinary,0,1,args)==CMD_RET_FAILURE);
 CHECK(command_calls==before && pa220_maintenance.unsafe_cleanup);
 CHECK(cmd_call(&help,0,1,args)==7 && command_calls==before+1);
 CHECK(cmd_call(&pa220,0,3,status)==CMD_RET_SUCCESS);
 maintenance_fixture_reset(); registered=0;
 pa220_maintenance_enter_cli(); registered=1; command_calls=0;
 CHECK(pa220_maintenance_status()==PA220_MAINTENANCE_FAILED);
 CHECK(cmd_call(&ordinary,0,1,args)==7 && command_calls==1);
 CHECK(pa220_maintenance_status()==PA220_MAINTENANCE_FAILED);
 CHECK(cmd_call(&pa220,0,3,start)==CMD_RET_SUCCESS);
 CHECK(pa220_maintenance_status()==PA220_MAINTENANCE_RUNNING);
 CHECK(pa220_maintenance_disable()==CMD_RET_SUCCESS);
 maintenance_fixture_reset(); pa220_maintenance_enter_cli();
 current_device=&other;
 pa220_maintenance_poll();
 CHECK(pa220_maintenance.unsafe_cleanup && pa220_maintenance.failed);
 CHECK(cmd_call(&ordinary,0,1,args)==CMD_RET_FAILURE);
 /* Fixture models a reboot after the unsafe ownership-loss scenario. */
 memset(&pa220_web_runtime,0,sizeof(pa220_web_runtime));
 maintenance_fixture_reset(); pa220_maintenance_enter_cli();
 CHECK(cmd_call(&failresume,0,1,args)==7);
 CHECK(pa220_maintenance_status()==PA220_MAINTENANCE_FAILED);
 printf("PA220 actual command hook + controller: %u checks, %u failures\n",checks,failures);
 return failures ? 1 : 0;
}
'''
with tempfile.TemporaryDirectory(prefix='pa220-cli-hooks-') as d:
    c=Path(d)/'test.c'; c.write_text(source)
    exe=str(Path(d)/'test')
    paths=['net/tcp.c','net/http_request.c','net/http_handler.c','net/http_handler_uboot.c',
           'net/pa220_dhcpd_core.c','net/pa220_dhcpd_adapter.c',
           'net/pa220_ubootenter.c','net/pa220_fsdata.c',
           'board/octeon/pa220/pa220_image.c','board/octeon/pa220/pa220_partition.c',
           'board/octeon/pa220/pa220_install_plan.c']
    command=[os.environ.get('CC','cc'),'-std=gnu99','-O1','-g','-Wall','-Wextra',
             '-DPA220_IMAGE_HOST_TEST','-DPA220_PARTITION_HOST_TEST',
             '-DPA220_INSTALL_PLAN_HOST_TEST',
             '-I'+str(root/'tests/host/http_lifecycle/include'),'-I'+str(root/'u-boot/include'),
             str(c)]+[str(root/'u-boot'/p) for p in paths]+['-o',exe]
    subprocess.run(command,check=True)
    subprocess.run([exe],check=True)
