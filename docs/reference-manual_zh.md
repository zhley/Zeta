# Zeta 语言参考手册

## 目录

1. [词法](#1-词法)
2. [类型与值](#2-类型与值)
3. [变量与作用域](#3-变量与作用域)
4. [表达式](#4-表达式)
5. [语句](#5-语句)
6. [函数](#6-函数)
7. [类与实例](#7-类与实例)
8. [数组、映射与字符串](#8-数组映射与字符串)
9. [协议](#9-协议)
10. [内置函数](#10-内置函数)
11. [错误处理](#11-错误处理)
12. [模块](#12-模块)
13. [语法摘要](#13-语法摘要)

---

## 1. 词法

### 1.1 注释

支持两种注释：

```zeta
// 行注释，直到行尾

/*
   块注释。
   不支持嵌套。
*/
```

### 1.2 分隔符

分隔符包括空白字符和以下字符：

```text
( ) [ ] { } , ;
```

其中分号 `;` 用于分隔语句。

### 1.3 标识符与关键字

标识符由 ASCII 字母或下划线开头，后接 ASCII 字母、数字或下划线：

```zeta
foo  _bar  x1  MAX_VALUE
```

标识符区分大小写。

以下单词保留为关键字，不可用作标识符：

```text
var  let  fn  return  if  else  while  for  break  continue
class  extends  this  import  as  super
true  false  null  is
```

内置函数名（`print` 等）出现在调用位置时，按内置函数解析，所以不推荐用作标识符。

### 1.4 整数字面量

整数是 64 位有符号整数。支持十进制、二进制、八进制和十六进制：

```zeta
0
-42
1_000_000        // 下划线可出现在数字之间
0b1010           // 二进制，也可写作 0B1010
0o777            // 八进制，也可写作 0O777
0xFF             // 十六进制，也可写作 0Xff
```

### 1.5 浮点数字面量

浮点数使用 IEEE 754 双精度。浮点字面量包含小数点或指数部分：

```zeta
3.14
0.5
1.
1e5
2.5e-3
1_000.5 // 两数字之间可以加下划线
```

### 1.6 字符串字面量

字符串可以用单引号或双引号，两者语义相同：

```zeta
"hello"
'world'
""
```

支持的转义序列：

| 转义 | 含义 |
|---|---|
| `\n` | 换行 |
| `\t` | 制表符 |
| `\r` | 回车 |
| `\\` | 反斜杠 |
| `\'` | 单引号 |
| `\"` | 双引号 |

### 1.7 布尔与空值字面量

```zeta
true
false
null
```

`true`/`false` 的类型是 `Bool`，`null` 的类型是 `Null`。

### 1.8 函数字面量

函数字面量由 `fn`、参数列表和函数体组成，是表达式：

```zeta
fn(x) { return x + 1; }
fn() { return 42; }
fn(a, b) { return a * b; }
```

函数字面量产生一个 `Function` 值。函数的定义与调用见[函数](#6-函数)。

---

## 2. 类型与值

### 2.1 类型

Zeta 的值具有以下运行时类型：

| 类型名 | 说明 | 示例 |
|---|---|---|
| `Null` | 唯一的空值 `null` | `null` |
| `Int` | 64 位有符号整数 | `42`、`-7` |
| `Float` | IEEE 754 双精度浮点数 | `3.14`、`1e5` |
| `Bool` | 布尔值 | `true`、`false` |
| `String` | 不可变字符串 | `"hello"` |
| `Array` | 动态数组 | `[1, 2, 3]` |
| `Map` | 映射，哈希表 | `{a: 1}` |
| `Function` | 函数值 | `fn(x) { return x; }` |
| `Class` | 类值 | `Point` |
| `Instance` | 类的实例 | `Point(1, 2)` |
| `Error` | 错误值，由 `error()` 创建 | `error("End")` |

### 2.2 真值

任何值都可以用作条件。以下值为假：

- `null`
- `false`
- 整数 `0`
- 浮点数 `0.0`
- 空字符串 `""`
- 空数组 `[]`
- 空映射 `{:}`

其他值都是真，包括错误、函数、类、实例和非空容器。

`if`、`while`、`?:`、`&&`、`||`、`!`、`assert()` 都使用这套真值规则。需要严格的布尔值时，用 `bool(v)` 或 `!!v` 转换。

### 2.3 值与引用

- `Null`、`Int`、`Float`、`Bool`、`String`、`Function`、`Class`、`Error` 是值语义：赋值和传参传递值本身。
- `Array`、`Map`、`Instance` 是引用语义：赋值、传参、存入容器复制引用，多个变量可以指向同一个对象。

```zeta
var a = [1, 2];
var b = a;
b.add(3);
println(a.size());   // 3
```

`let` 固定变量绑定；对象内容仍可修改：

```zeta
let a = [1];
a.add(2);            // 修改数组内容
```

---

## 3. 变量与作用域

### 3.1 变量声明

变量用 `var` 声明可变绑定，用 `let` 声明只读绑定。初始化器可以省略，省略时值为 `null`：

```zeta
var x;                  // null
var y = 42;
let z = "hello";        // z 只读
var a = 1, b = a + 1;   // 同一声明从左到右初始化，b 为 2
```

### 3.2 全局变量与局部变量

模块顶层声明的变量是全局变量：

```zeta
var counter = 0;
let VERSION = "1.0";

fn bump() {
    counter += 1;
}
```

函数体内声明的变量、函数参数和循环变量是局部变量：

```zeta
fn sum_to(n) {
    var total = 0;
    var i = 1;
    while (i <= n) {
        total += i;
        i += 1;
    }
    return total;
}
```

全局变量在整个模块内可见，并在模块加载时初始化。局部变量在函数或块的执行过程中创建，只在所属作用域内可见。

### 3.3 作用域

```zeta
var x = "global";

fn demo() {
    var x = "local";
    {
        var y = "inner";
        println(x);      // local
        println(y);      // inner
    }
}
```

块语句 `{ ... }`、`if` 语句、`while` 语句以及 `for` 语句都会引入新的作用域。函数体本身也是一个作用域，参数和函数体顶层的局部变量处于同一作用域。

---

## 4. 表达式

### 4.1 运算符与优先级

从高到低：

| 优先级 | 运算符 | 结合性 | 说明 |
|---|---|---|---|
| 1 | `()` `[]` `.` | 左 | 调用、索引、成员访问 |
| 2 | `-` `!` `~` | 右 | 一元负号、逻辑非、按位取反 |
| 3 | `*` `/` `%` | 左 | 乘、除、取模 |
| 4 | `+` `-` | 左 | 加、减 |
| 5 | `<<` `>>` | 左 | 移位 |
| 6 | `&` | 左 | 按位与 |
| 7 | `^` | 左 | 按位异或 |
| 8 | `\|` | 左 | 按位或 |
| 9 | `==` `!=` `<` `>` `<=` `>=` `is` | 左 | 比较 |
| 10 | `&&` | 左 | 逻辑与（短路，返回操作数） |
| 11 | `\|\|` | 左 | 逻辑或（短路，返回操作数） |
| 12 | `?:` | 右 | 条件表达式 |

### 4.2 算术运算

| 运算 | 操作数 | 结果 |
|---|---|---|
| `+` | 两个数值 | 数值加法；`Int` 与 `Float` 混合时提升为 `Float` |
| `-` `*` `/` | 两个数值 | 数值运算；混合时提升为 `Float` |
| `/` | 两个 `Int` | 整数除法，向零截断：`10 / 3 == 3`、`-7 / 2 == -3` |
| `%` | 两个 `Int` | 取余，符号随被除数 |
| `-`（一元） | 数值 | 取负 |

整数除以零、整数对零取模产生运行期错误。

### 4.3 比较、相等与同一性

`<`、`>`、`<=`、`>=` 用于数值：`Int`、`Float` 或二者的混合。

`==` 和 `!=` 的相等规则如下：

| 类型 | 规则 |
|---|---|
| `Null` | 两个 `null` 相等 |
| `Int` / `Float` | 按数值比较，跨类型也成立：`1 == 1.0` 为 `true` |
| `Bool` | 两个布尔值相等 |
| `String` | 按内容比较 |
| `Array`、`Map`、`Class`、`Function` | 按对象/值身份比较 |
| `Instance` | 类直接定义 `_equals` 时调用相等协议；否则同一实例相等 |
| `Error` | 按错误码比较 |

`is` 要求类型和负载完全相同：

```zeta
class Point {
    var x = 0;

    fn _init(x) {
        this.x = x;
    }

    fn _equals(other) {
        return this.x == other.x;
    }
}

var p = Point(1);
p is p              // true
p == Point(1)       // true
p is Point(1)       // false
```

### 4.4 逻辑运算

`&&`、`||` 和 `!` 使用[真值](#22-真值)规则。

`&&` 与 `||` 短路求值，并返回操作数本身：

- `a && b`：`a` 为假时返回 `a`，否则返回 `b`。
- `a || b`：`a` 为真时返回 `a`，否则返回 `b`。

```zeta
(1 && 2) == 2       // true
(0 && 2) == 0       // true
(2 || 3) == 2       // true
(0 || 3) == 3       // true
("" || "b") == "b"  // true
```

`!` 返回 `Bool`：`!x` 等价于 `bool(x) == false`。

### 4.5 条件表达式

```text
condition ? expr1 : expr2
```

条件按真值判断，只求值被选中的分支。该表达式是右结合的。

```zeta
var s = score >= 60 ? "pass" : "fail";
var n = a ? b : c ? d : e;    // a ? b : (c ? d : e)
```

### 4.6 调用、成员访问与索引

```zeta
f(a, b)          // 调用函数值
obj.field        // 读取实例字段
obj.method(a)    // 调用方法
arr[i]           // 数组索引
map[key]         // 映射索引
super.method(a)  // 调用父类方法
```

### 4.7 数组与映射表达式

数组和映射表达式，可以包含任意表达式：

```zeta
[]
[1]
[1, 2, 3]
[1, [2, 3], "x", x, foo(), obj.field, any_expr]
```

```zeta
{:}
{name: "Alice", age: 30}
{1: "int", 1.5: "float", true: "bool", null: "null"}
{["a" + suffix]: 1}
```

空映射写作 `{:}`。

映射的键可以写作标识符（作为字符串键）、整数字面量、浮点字面量、字符串字面量、布尔字面量、`null`，或计算键 `[表达式]`；键表达式可以是任意表达式。

重复的键只保留最后一个值：`{1: "a", 1: "b"}` 只有一个键，值为 `"b"`。

### 4.8 常量表达式

常量表达式是指在编译期可求值的表达式。模块顶层全局变量和类的字段默认值使用常量表达式。

常量表达式包括：

- 标量字面量：整数、浮点数、字符串、布尔、`null`；
- 只含常量表达式的数组表达式、映射表达式；
- 函数字面量；
- 由常量构成、可在编译期求值的运算，例如 `1 + 2`、`"a" + "b"`、`2 > 1`、`true ? 1 : 2`。

```zeta
let VERSION = "1.0";
var table = [1, 2, 3];
var config = {name: "zeta", version: 1};
```

---

## 5. 语句

### 5.1 赋值

赋值是语句，支持以下目标：

```zeta
x = 1;             // 可变变量
obj.field = 1;     // 实例字段
arr[i] = 1;        // 数组元素
map[key] = 1;      // 映射条目
mod.name = 1;      // 导入模块的可变全局变量
```

复合赋值：

```zeta
x += 1;
x -= 1;
x *= 2;
x /= 2;
x %= 2;
x &= mask;
x |= mask;
x ^= mask;
x <<= 1;
x >>= 1;
```

`a op= b` 读取 `a`、应用运算、把结果写回 `a`。

### 5.2 表达式语句

表达式加 `;` 构成表达式语句，结果被丢弃：

```zeta
foo();
x + 1;
```

空语句：

```zeta
;
```

### 5.3 if

```text
if (condition) statement

if (condition) statement else statement
```

条件使用真值规则。分支可以是单条语句或块：

```zeta
if (x > 0) {
    println("positive");
} else if (x == 0) {
    println("zero");
} else {
    println("negative");
}
```

### 5.4 while

```text
while (condition) statement
```

条件在每轮开始时检查，条件为真时执行循环体。

```zeta
var i = 0;
while (i < 3) {
    println(i);
    i += 1;
}
```

### 5.5 for-in

```text
for (variable : iterable) statement
```

`for-in` 语句实际上是 `while` 循环的语法糖，等价于：

```zeta
{
    var it = iter(iterable);
    var variable = next(it);
    while (check(variable)) {
        statement
        variable = next(it);
    }
}
```

用法：

```zeta
for (item : [1, 2, 3]) {
    println(item);
}

for (key : {a: 1, b: 2}) {
    println(key);        // 输出键
}
```

循环变量在循环开始时声明，作用域限于循环（包括循环体）。实现了[迭代协议](#94-迭代协议)的对象都可以使用 `for-in` 语法进行迭代。

需要注意，迭代不能产生 `Error` 类型的元素，否则会导致循环提前结束，此时必须改用 `while` 循环。

### 5.6 break 与 continue

```zeta
while (true) {
    if (done) {
        break;
    }
    if (skip) {
        continue;
    }
    work();
}
```

`break` 结束最近一层循环，`continue` 进入最近一层循环的下一次迭代。

### 5.7 return

```zeta
return;
return value;
```

`return` 结束当前函数或方法；执行到函数末尾时隐式返回 `null`。

---

## 6. 函数

### 6.1 定义与调用

```zeta
fn add(a, b) {
    return a + b;
}
```

函数定义等价于把同形的函数字面量赋给一个名字：

```zeta
let add = fn(a, b) { return a + b; };
```

函数定义位于模块顶层；类体中的 `fn` 定义方法（见[类与实例](#7-类与实例)）。

函数字面量是表达式，可以赋值、传参、返回、存入容器，也可以立即调用：

```zeta
var double = fn(x) { return x * 2; };
assert(double(5) == 10);

var apply = fn(f, x) { return f(x); };
assert(apply(fn(y) { return y + 1; }, 10) == 11);
```

调用时实参个数与形参个数一致。所有函数都返回一个值；`return` 不带值或执行到末尾时返回 `null`。参数按赋值语义传递，在函数体内是可变局部变量。

函数是一等值，类型为 `Function`，可以赋值、传参、返回、存入数组或映射：

```zeta
var f = add;
assert(f(2, 3) == 5);
```

函数可以递归调用自身：

```zeta
fn factorial(n) {
    if (n <= 1) {
        return 1;
    }
    return n * factorial(n - 1);
}
```

---

## 7. 类与实例

### 7.1 类与实例

类定义由字段和方法组成：

```zeta
class Point {
    var x = 0;
    var y = 0;

    fn length_sq() {
        return this.x * this.x + this.y * this.y;
    }
}
```

调用类创建实例：

```zeta
var p = Point();
p.x = 3;
p.y = 4;
assert(p.length_sq() == 25);
```

类本身是 `Class` 值，实例的类型是 `Instance`。构造过程与 `_init` 见[构造协议](#92-构造协议)。

### 7.2 字段

字段在类体中使用 `var` 声明，默认值必须是[常量表达式](#48-常量表达式)；省略初始化器时默认值为 `null`。实例创建时按类中的默认值初始化字段，字段通过 `obj.field`（外部）或 `this.field`（方法内）访问和赋值。

### 7.3 方法

类体中的 `fn` 定义方法。方法通过 `对象.方法名(参数)` 调用；方法内用 `this` 引用当前实例，`this` 由调用方绑定。方法可以返回 `this` 实现链式调用：

```zeta
class Counter {
    var value = 0;

    fn inc() {
        this.value += 1;
        return this;
    }

    fn get() {
        return this.value;
    }
}

var c = Counter();
assert(c.inc().inc().get() == 2);
```

字段和方法是两个独立的命名空间，同一个类中可以有同名字段和方法：

```zeta
class Foo {
    var bar = fn () { return 42; };

    fn bar() {
        return this.bar + 1;
    }
}
```

### 7.4 继承

继承形式为 `class 子类 extends 父类 { ... }`。子类继承父类的字段和方法，可以覆盖同名方法；方法调用按实例的实际类沿继承链查找，动态分派。子类可以声明与父类同名的字段，子类的默认值优先。其他模块的类通过 `extends 模块别名.类名` 继承（见[模块](#12-模块)）。

```zeta
class Animal {
    var name = "";

    fn _init(name) {
        this.name = name;
    }

    fn speak() {
        return "Animal " + this.name;
    }
}

class Dog extends Animal {
    var breed = "";

    fn _init(name, breed) {
        super._init(name);
        this.breed = breed;
    }

    fn speak() {
        return "Dog " + this.name + " (" + this.breed + ")";
    }
}
```

### 7.5 `super`

`super.方法名(参数)` 调用父类实现。查找从当前方法所属的类的父类开始：

```zeta
class A {
    fn who() { return "A"; }
}

class B extends A {
    fn who() { return "B+" + super.who(); }
}

class C extends B {
    fn who() { return "C+" + super.who(); }
}

var c = C();
assert(c.who() == "C+B+A");
```

在 `C.who` 中，`super` 从 `C` 的父类（即 `B`）开始查找；在 `B.who` 中，`super` 从 `B` 的父类（即 `A`）开始查找。

`super` 的形式是 `super.method(...)`，出现在方法体内。

### 7.6 类值

类是 `Class` 值，实例的类型是 `Instance`。类值可以赋值、传参、返回、存入数组或映射；调用类值创建实例；同一个类值在 `is` 下相同：

```zeta
class Point {
    var x = 0;

    fn _init(x) {
        this.x = x;
    }

    fn who() {
        return "Point";
    }
}

var cls = Point;
var p = cls(3);
assert(p.x == 3);
assert(type(cls) == "Class");
```

可以用 `类名.方法名(实例, 参数...)` 显式调用类中定义的方法，第一个实参作为 `this`：

```zeta
assert(Point.who(p) == "Point");
```

---

## 8. 数组、映射与字符串

### 8.1 数组

数组 `Array` 是原生类型，可以存储任意类型的值，长度可动态增长。

#### 8.1.1 创建

```zeta
var a = [1, 2, 3];
var b = array(3);        // 3 个元素，全部为 null
var c = array(0);        // 空数组
```

`array(n)` 要求 `n` 是非负 `Int`。

#### 8.1.2 索引

```zeta
a[0] = 10;
var x = a[0];
```

索引从 0 开始，类型为 `Int`；有效范围是 `0` 到 `size() - 1`。

#### 8.1.3 方法

| 方法 | 说明 |
|---|---|
| `arr.size()` | 返回元素个数（`Int`） |
| `arr.add(v)` | 在末尾追加 `v`，返回 `null` |

```zeta
var a = [];
a.add(1);
a.add(2);
assert(a.size() == 2);
```

#### 8.1.4 迭代

数组内置了迭代协议，按顺序产生元素：

```zeta
var a = [10, 20, 30];
var it = iter(a);
next(it); // 10
next(it); // 20
next(it); // 30
next(it); // error("End")
```

### 8.2 映射

映射是键到值的哈希表，键和值可以是任意类型。

#### 8.2.1 创建

```zeta
var m = {name: "Alice", age: 30};
var empty = {:};
var m2 = map(8);         // 空映射，8 是容量提示
```

`map(n)` 要求 `n` 是非负 `Int`；`n` 是初始容量提示，条目数从 0 开始。

#### 8.2.2 访问与修改

```zeta
m["name"] = "Bob";
var name = m["name"];

m[1] = "int key";
m[true] = "bool key";
m[null] = "null key";
```

读取键对应的值；键不存在时产生 `Name` 错误。写入键会插入或更新条目。

#### 8.2.3 键的相等

键相等与 `is` 相同，唯一例外是字符串按键内容比较。

```zeta
var m = {1: "a", 1.0: "b"};
assert(m.size() == 2);
assert(m[1] == "a");
assert(m[1.0] == "b");
```

#### 8.2.4 方法

| 方法 | 说明 |
|---|---|
| `m.size()` | 返回条目数（`Int`） |

#### 8.2.5 迭代

映射迭代产生键，不保证顺序。

```zeta
var m = {b: 1, a: 2};
var it = iter(m);
next(it); // "a"
next(it); // "b"
next(it); // error("End")
```

### 8.3 字符串

`String` 是不可变字符串，按 ASCII 字符处理。

| 表达式 | 说明 |
|---|---|
| `s.len()` | 返回长度（`Int`） |
| `a + b` | 拼接两个字符串，返回新的 `String` |
| `a == b` | 按内容比较 |

字符串拼接使用两个字符串操作数；其他类型先经 `str()` 转换：

```zeta
var s = "n = " + str(42);
```

---

## 9. 协议

### 9.1 协议方法

协议方法是指一类定义在类中的具有特定名字（通常以下划线开头）和参数的方法，它们会在协议触发时被隐式调用。类直接定义协议指定的方法，就为该类实现了对应协议。继承自父类的协议方法是无效的。

| 方法 | 协议 |
|---|---|
| `_init` | 构造 |
| `_equals` | 相等 |
| `_iter` | 可迭代对象 |
| `_next` | 迭代器 |

### 9.2 构造协议

需要实现 `_init` 方法，可以有任意参数，这些参数来自类调用时的实参。

调用类值时会创建实例，初始化字段后在实例上调用 `_init`：

```zeta
class Vec2 {
    var x = 0;
    var y = 0;

    fn _init(x, y) {
        this.x = x;
        this.y = y;
    }
}

var v = Vec2(3, 4);
```

类调用表达式的值是新实例。`_init` 的形参对应构造实参；`this` 在方法内可用。子类实现自己的 `_init`；需要复用父类初始化时调用 `super._init(...)`。

### 9.3 相等协议

需要实现 `_equals` 方法，接收一个参数，表示另一个要比较的值，返回一个 `Bool` 值表示是否相等。

相等语义判定时调用该方法：

```zeta
class Vec2 {
    var x = 0;
    var y = 0;

    fn _init(x, y) {
        this.x = x;
        this.y = y;
    }

    fn _equals(other) {
        return this.x == other.x && this.y == other.y;
    }
}

assert(Vec2(1, 2) == Vec2(1, 2));
assert(Vec2(1, 2) != Vec2(3, 4));
```

### 9.4 迭代协议

需要实现 `_iter` 方法，返回一个迭代器对象。迭代器对象需要实现 `_next` 方法，返回下一个值；迭代结束时返回一个错误值，通常用 `error("End")`。

```zeta
class Range {
    var start = 0;
    var end = 0;

    fn _init(start, end) {
        this.start = start;
        this.end = end;
    }

    fn _iter() {
        return RangeIter(this.start, this.end);
    }
}

class RangeIter {
    var current = 0;
    var end = 0;

    fn _init(current, end) {
        this.current = current;
        this.end = end;
    }

    fn _next() {
        if (this.current >= this.end) {
            return error("End");
        }
        var value = this.current;
        this.current += 1;
        return value;
    }
}

for (i : Range(1, 4)) {
    println(i);        // 1, 2, 3
}
```

`for-in`、`iter()`、`next()` 都使用迭代协议。

---

## 10. 内置函数

内置函数按名字调用。

| 函数 | 说明 |
|---|---|
| `print(v)` | 输出 `v` 的文本表示，返回 `null` |
| `println(v)` | 输出 `v` 的文本表示并换行，返回 `null` |
| `input()` | 从标准输入读取一个以空白分隔的字符串，返回 `String` |
| `array(n)` | 创建含 `n` 个 `null` 的数组 |
| `map(n)` | 创建空映射，`n` 为容量提示 |
| `iter(v)` | 获取迭代器 |
| `next(it)` | 取迭代器指向的值，移动迭代器，结束时返回 `Error` |
| `error(code)` | 用字符串错误码创建 `Error` 值 |
| `check(v)` | `v` 为 `Error` 时返回 `false`，其他值返回 `true` |
| `type(v)` | 返回类型名 `String` |
| `int(v)` | 转换为 `Int` |
| `float(v)` | 转换为 `Float` |
| `bool(v)` | 按真值转换为 `Bool` |
| `str(v)` | 转换为文本 `String` |
| `assert(cond)` | 断言；条件为假时终止程序 |

### 10.1 `type()`

`type(v)` 返回值的类型名：

```zeta
type(null)        // "Null"
type(1)           // "Int"
type(1.0)         // "Float"
type("x")         // "String"
type([1])         // "Array"
type({a: 1})      // "Map"
type(Point)       // "Class"
type(Point(1))    // "Instance"
type(error("E"))  // "Error"
```

### 10.2 类型转换

`int(v)`：

- `Int` 原样返回；
- `Float` 向零截断：`int(3.7) == 3`、`int(-3.7) == -3`；
- `Bool` 转成 `1` 或 `0`；
- `String` 解析为整数，允许前后空白、可选正负号、`0b`/`0o`/`0x` 前缀以及数字间下划线。

`float(v)`：

- `Float` 原样返回；
- `Int` 转成浮点；
- `Bool` 转成 `1.0` 或 `0.0`；
- `String` 解析为浮点数，允许前后空白、正负号、小数、指数、数字间下划线，以及 `inf`/`nan` 等特殊值。

`bool(v)`：按[真值](#22-真值)规则返回 `true` 或 `false`。

`str(v)`：返回 `v` 的文本表示，结果为 `String`。

### 10.3 断言

```zeta
assert(x > 0);
assert(name != null);
```

`assert(cond)` 以真值判断；条件为假时产生断言错误并终止程序。成功时返回 `null`。

---

## 11. 错误处理

### 11.1 运行期错误

类型不匹配、除零、缺失字段或键、数组越界、参数个数不符、转换失败、断言失败等产生运行期错误，并终止程序。

### 11.2 错误值

可恢复错误应返回一个 `Error` 值交给调用方处理。

`error(code)` 创建一个 `Error` 值，`code` 是字符串：

```zeta
var e = error("End");
```

调用方可使用 `check` 检查返回值是否为 `Error`，或进一步通过 `==` 判断错误码：

```zeta
var e = foo();
if (check(e)) {
    // e 是正常值
} else if (e == error("End")) {
    // 处理 End 错误
} else if (e == error("NotFound")) {
    // 处理 NotFound 错误
} else {
    // 其他错误
}
```

错误值按错误码比较；错误码相同则相等。对 `Error` 而言，`is` 与 `==` 等价。`next()` 在迭代结束时返回 `error("End")`。

---

## 12. 模块

### 12.1 模块导入

导入语句位于模块顶层，并位于其他声明之前：

```zeta
import "path/to/module";
import "path/to/module" as alias;
```

每个模块只加载一次，所有导入方共享同一份模块状态。

带 `as` 的导入通过别名访问模块的顶层变量、函数和类：

```zeta
import "math" as math;

fn main() {
    var x = math.sqrt(2);
    var pi = math.PI;
    math.counter += 1;
}
```

不带 `as` 的导入把被导入模块的顶层名字引入当前模块的非限定命名空间：

```zeta
import "shapes";

fn main() {
    var s = Shape("circle");
}
```

模块的所有顶层声明（`var`/`let`、`fn`、`class`）都是导出的。导入模块的可变全局变量是共享的；导入模块的 `let` 全局变量是只读的。

类继承其他模块的类时写作：

```zeta
import "shapes" as shapes;

class Circle extends shapes.Shape {
    var radius = 0;
}
```

---

## 13. 语法摘要

以下 EBNF 概括了 Zeta 的语法。空白和注释在记号之间自由出现。

```ebnf
program     ::= import* topdecl*

import      ::= "import" STRING [ "as" IDENT ] ";"

topdecl     ::= vardecl ";"
              | funcdecl
              | classdecl

vardecl     ::= ("var" | "let") var ("," var)*
var         ::= IDENT [ "=" expr ]

funcdecl    ::= "fn" IDENT "(" [ params ] ")" block
params      ::= IDENT ("," IDENT)*

classdecl   ::= "class" IDENT [ "extends" IDENT [ "." IDENT ] ] "{" classmember* "}"
classmember ::= vardecl ";" | funcdecl

block       ::= "{" stmt* "}"

stmt        ::= vardecl ";"
              | block
              | expr assignop expr ";"
              | expr ";"
              | "if" "(" expr ")" stmt [ "else" stmt ]
              | "while" "(" expr ")" stmt
              | "for" "(" IDENT ":" expr ")" stmt
              | "break" ";"
              | "continue" ";"
              | "return" [ expr ] ";"
              | ";"

assignop    ::= "=" | "+=" | "-=" | "*=" | "/=" | "%="
              | "&=" | "|=" | "^=" | "<<=" | ">>="

expr        ::= cond

cond        ::= or [ "?" expr ":" expr ]

or          ::= and ( "||" and )*
and         ::= rel ( "&&" rel )*
rel         ::= bitor ( ( "==" | "!=" | "<" | ">" | "<=" | ">=" | "is" ) bitor )*
bitor       ::= bitxor ( "|" bitxor )*
bitxor      ::= bitand ( "^" bitand )*
bitand      ::= shift ( "&" shift )*
shift       ::= add ( ( "<<" | ">>" ) add )*
add         ::= mul ( ( "+" | "-" ) mul )*
mul         ::= unary ( ( "*" | "/" | "%" ) unary )*
unary       ::= ( "-" | "!" | "~" ) unary | postfix

postfix     ::= primary postfixop*
postfixop   ::= "(" [ args ] ")"
              | "." IDENT [ "(" [ args ] ")" ]
              | "[" expr "]"

primary     ::= IDENT
              | "this"
              | "super" "." IDENT "(" [ args ] ")"
              | literal
              | "(" expr ")"

args        ::= expr ("," expr)*

literal     ::= INT | FLOAT | STRING | "true" | "false" | "null"
              | arraylit | maplit | funclit

arraylit    ::= "[" [ expr ("," expr)* ] "]"

maplit      ::= "{" maplist "}" | "{" ":" "}"
maplist     ::= mapentry ("," mapentry)*
mapentry    ::= mapkey ":" expr
mapkey      ::= IDENT | INT | FLOAT | STRING | "true" | "false" | "null"
              | "[" expr "]"

funclit     ::= "fn" "(" [ params ] ")" block
```
