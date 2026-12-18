"""Build the isolated 5G registration or EPC attach adapter from a Meson tree."""

import argparse
from collections import namedtuple
import json
from pathlib import Path
import shlex
import subprocess


AMBR_OVERRIDE = """
        {
            const char *configured = getenv("GLOBEX5GS_PERF_AMBR_GBPS");

            if (configured && *configured) {
                const char *paths[] = {
                    "ambr.downlink", "ambr.uplink",
                    "slice.0.session.0.ambr.downlink", "slice.0.session.0.ambr.uplink",
                };
                bson_iter_t iter, direction, unit, value;
                char *end;
                long gbps = strtol(configured, &end, 10);
                unsigned int field;

                ogs_assert(*end == 0 && gbps >= 1 && gbps <= 4000);
                for (field = 0; field < OGS_ARRAY_SIZE(paths); field++) {
                    ogs_assert(bson_iter_init(&iter, doc));
                    ogs_assert(bson_iter_find_descendant(&iter, paths[field], &direction));
                    ogs_assert(bson_iter_recurse(&direction, &unit));
                    ogs_assert(bson_iter_find(&unit, "unit"));
                    ogs_assert(BSON_ITER_HOLDS_INT32(&unit) && bson_iter_int32(&unit) == 3);
                    ogs_assert(bson_iter_recurse(&direction, &value));
                    ogs_assert(bson_iter_find(&value, "value"));
                    ogs_assert(BSON_ITER_HOLDS_INT32(&value));
                    bson_iter_overwrite_int32(&value, (int32_t)gbps);
                }
                printf("Benchmark UE and session AMBR: %ld Gbps in each direction\\n", gbps);
            }
        }
"""

ADAPTER = """
    {
        const char *ready = getenv("GLOBEX5GS_PERF_READY");
        const char *done = getenv("GLOBEX5GS_PERF_DONE");
        struct sockaddr_in local;
        socklen_t length = sizeof(local);
        char ue[INET_ADDRSTRLEN], gnb[INET_ADDRSTRLEN], upf[INET_ADDRSTRLEN];
        FILE *state;

        ogs_assert(ready && done);
        sess = test_sess_find_by_psi(test_ue[0], 5);
        ogs_assert(sess && sess->ue_ip.ipv4 && sess->upf_n3_ip.ipv4);
        qos_flow = test_qos_flow_find_by_qfi(sess, 1);
        ogs_assert(qos_flow);
        ogs_assert(!getsockname(gtpu->sock->fd, (struct sockaddr *)&local, &length));
        ogs_assert(inet_ntop(AF_INET, &sess->ue_ip.addr, ue, sizeof(ue)));
        ogs_assert(inet_ntop(AF_INET, &local.sin_addr, gnb, sizeof(gnb)));
        ogs_assert(inet_ntop(AF_INET, &sess->upf_n3_ip.addr, upf, sizeof(upf)));
        testgnb_gtpu_close(gtpu);
        /* Let the completed NGAP response become an active downlink FAR on N4. */
        ogs_msleep(750);
        state = fopen(ready, "wx");
        ogs_assert(state);
        fprintf(state, "%s %s %s %u %u %u\\\\n",
                ue, gnb, upf, sess->upf_n3_teid, sess->gnb_n3_teid, qos_flow->qfi);
        ogs_assert(!fclose(state));
        while (access(done, F_OK))
            ogs_msleep(50);
        gtpu = test_gtpu_server(1, AF_INET);
        ogs_assert(gtpu);
    }
"""

# The EPC hold point runs after the default bearer has carried IPv4 and IPv6
# pings, so the SGW-U downlink FAR already points at the simulated eNB. The
# generator replaces the eNB S1-U socket. QFI 0 selects the plain G-PDU header.
EPC_ADAPTER = """
    {
        const char *ready = getenv("GLOBEX5GS_PERF_READY");
        const char *done = getenv("GLOBEX5GS_PERF_DONE");
        struct sockaddr_in local;
        socklen_t length = sizeof(local);
        char ue[INET_ADDRSTRLEN], enb[INET_ADDRSTRLEN], sgwu[INET_ADDRSTRLEN];
        FILE *state;

        ogs_assert(ready && done);
        ogs_assert(sess->ue_ip.ipv4 && bearer->sgw_s1u_ip.ipv4);
        ogs_assert(!getsockname(gtpu->sock->fd, (struct sockaddr *)&local, &length));
        ogs_assert(inet_ntop(AF_INET, &sess->ue_ip.addr, ue, sizeof(ue)));
        ogs_assert(inet_ntop(AF_INET, &local.sin_addr, enb, sizeof(enb)));
        ogs_assert(inet_ntop(AF_INET, &bearer->sgw_s1u_ip.addr, sgwu, sizeof(sgwu)));
        test_gtpu_close(gtpu);
        state = fopen(ready, "wx");
        ogs_assert(state);
        fprintf(state, "%s %s %s %u %u 0\\n",
                ue, enb, sgwu, bearer->sgw_s1u_teid, bearer->enb_s1u_teid);
        ogs_assert(!fclose(state));
        while (access(done, F_OK))
            ogs_msleep(50);
        gtpu = test_gtpu_server(1, AF_INET);
        ogs_assert(gtpu);
    }

"""


def adapt_registration(text):
    text = text.replace("#define NUM_OF_TEST_UE 3", "#define NUM_OF_TEST_UE 1")
    if "#define NUM_OF_TEST_UE 1" not in text:
        raise SystemExit("unexpected registration fixture UE declaration")
    subscriber = "        doc = test_db_new_simple(test_ue[i]);\n"
    if text.count(subscriber) != 1:
        raise SystemExit("unexpected registration fixture subscriber AMBR source")
    text = text.replace(subscriber, subscriber + AMBR_OVERRIDE, 1)
    first = text.index("    for (i = 0; i < NUM_OF_TEST_UE; i++) {\n        int target")
    last = text.index("    for (i = 0; i < NUM_OF_TEST_UE; i++) {", first + 1)
    return text[:first] + ADAPTER.replace("\\\\n", "\\n") + text[last:]


def adapt_attach(text):
    subscriber = "    doc = test_db_new_simple(test_ue);\n"
    detach = "    /* Send Detach Request */\n"
    if text.count(subscriber) != 1 or text.count(detach) != 1:
        raise SystemExit("unexpected EPC attach fixture source")
    text = text.replace(subscriber, subscriber + AMBR_OVERRIDE, 1)
    return text.replace(detach, EPC_ADAPTER.replace("\\\\n", "\\n") + detach, 1)


# The test source to adapt, the test program it is linked into, the
# adapted executable and the source transform.
Fixture = namedtuple("Fixture", "source program executable adapt")
FIXTURES = {
    "5gc": Fixture("multi-ue-test.c", "tests/registration/registration",
                   "registration-perf", adapt_registration),
    "epc": Fixture("simple-test.c", "tests/attach/attach", "attach-perf", adapt_attach),
}


def prepare(build, scratch, fixture="5gc"):
    source, program, executable, adapt = FIXTURES[fixture]
    command_db = json.loads((build / "compile_commands.json").read_text())
    compile_entry = next(entry for entry in command_db
                         if entry["file"].endswith("/" + Path(program).parent.name + "/" + source))
    original = (build / compile_entry["file"]).resolve()
    text = adapt(original.read_text())
    text = text.replace('#include "test-common.h"', '#include "test-common.h"\n#include <unistd.h>')
    # ABTS derives the suite name from the C source basename.
    path = scratch / source
    path.write_text(text)
    obj = scratch / (executable + ".o")
    compile_args = shlex.split(compile_entry["command"])
    original_obj = compile_args[compile_args.index("-o") + 1]
    compile_args[compile_args.index("-o") + 1] = str(obj)
    compile_args[compile_args.index("-c") + 1] = str(path)
    for option in ("-MF", "-MQ"):
        if option in compile_args:
            index = compile_args.index(option)
            compile_args[index + 1] = str(obj) + (".d" if option == "-MF" else "")
    subprocess.run(compile_args, check=True, cwd=build)
    lines = subprocess.check_output(
        ["ninja", "-t", "commands", program], cwd=build, text=True
    ).splitlines()
    target = scratch / executable
    link = shlex.split(lines[-1])
    program_dir = build / Path(program).parent
    link = [argument.replace("$ORIGIN", str(program_dir)) for argument in link]
    link[link.index(original_obj)] = str(obj)
    link[link.index("-o") + 1] = str(target)
    subprocess.run(link, check=True, cwd=build)
    for name in ("n3-traffic", "n3-tun"):
        subprocess.run(["cc", "-std=c11", "-O3", "-Wall", "-Wextra", "-Werror", "-pthread",
                        str(Path(__file__).with_name(name + ".c")),
                        "-o", str(scratch / name)], check=True)
    print(target)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    parser.add_argument("scratch", type=Path)
    parser.add_argument("--epc", action="store_const", const="epc", default="5gc",
                        dest="fixture", help="adapt the EPC attach fixture instead")
    args = parser.parse_args()
    args.scratch.mkdir(mode=0o700, parents=True, exist_ok=True)
    prepare(args.build.resolve(strict=True), args.scratch.resolve(strict=True), args.fixture)
