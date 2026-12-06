import asyncio
async def main():
    p = await asyncio.create_subprocess_exec("/bin/echo","child-out",stdout=asyncio.subprocess.PIPE)
    out,_ = await asyncio.wait_for(p.communicate(),5); print("subprocess", out.strip(), p.returncode)
    srv = await asyncio.start_server(lambda r,w: (w.write(b"pong"), w.close()), "127.0.0.1", 8765)
    rd, wr = await asyncio.open_connection("127.0.0.1", 8765); print("tcp", await rd.read(4)); wr.close(); srv.close()
asyncio.run(main()); print("ASYNCIO OK")
