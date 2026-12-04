#include <iostream>
#include <string>
#include <vector>
#include <map>
#include <algorithm>
#include <memory>
#include <stdexcept>
#include <thread>
#include <mutex>
#include <sstream>
#include <cmath>
struct Shape { virtual ~Shape(){} virtual double area() const = 0; };
struct Circle : Shape { double r; Circle(double r):r(r){} double area() const override { return M_PI*r*r; } };
int main(int argc, char**argv){
    std::vector<std::unique_ptr<Shape>> v; v.emplace_back(new Circle(2.0));
    std::map<std::string,int> m{{"b",2},{"a",1}}; std::string s="hello from C++";
    std::sort(s.begin(), s.end());
    std::ostringstream os; os << "area=" << v[0]->area();
    try { throw std::runtime_error("caught exception ok"); } catch (const std::exception&e){ std::cout << e.what() << "\n"; }
    int counter=0; std::mutex mu; { std::lock_guard<std::mutex> g(mu); counter=42; }   /* std::thread needs kernel threads (clone/futex): not available yet */
    std::cout << os.str() << " map=" << m["a"] << m["b"] << " sorted='" << s << "' mutex=" << counter << " argc=" << argc << std::endl;
    return 0;
}
