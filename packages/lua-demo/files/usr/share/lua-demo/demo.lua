print("lua " .. _VERSION .. " running on Nex")
local t = {}
for i = 1, 10 do t[#t+1] = i * i end
print("squares: " .. table.concat(t, ", "))
local function fib(n) if n < 2 then return n end return fib(n-1) + fib(n-2) end
print("fib(20) = " .. fib(20))
print("os.time() = " .. os.time())
